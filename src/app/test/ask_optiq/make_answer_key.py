# Copyright Advanced Micro Devices, Inc.
# SPDX-License-Identifier: MIT

"""Writes the answer key roc-optiq-cli --eval grades Ask Optiq against.

Every expected figure comes from the trace's raw rocpd tables, read here with
plain SQL, never from Optiq: a defect in Optiq's own summary then fails an eval
instead of quietly becoming the truth. The one thing taken from Optiq is the
trace's fingerprint, which is how an eval recognises the trace the key was made
from; print it with

    roc-optiq-cli --file <trace.db> --fingerprint > fingerprint.json

then

    py -3 make_answer_key.py --db <trace.db> --fingerprint fingerprint.json \\
        --out <trace>.answers.json

The trace is opened read-only. Optiq caches its own tables inside any trace it
opens, so the file's bytes are no way to identify it; the fingerprint is.
"""

import argparse
import codecs
import contextlib
import json
import pathlib
import sqlite3
import sys

KEY_FORMAT = "ask-optiq-answer-key"
KEY_VERSION = 1
PERCENT_DIGITS = 4
NANOSECONDS_DIGITS = 3


def open_read_only(path):
    uri = pathlib.Path(path).resolve().as_uri() + "?mode=ro"
    return sqlite3.connect(uri, uri=True)


def guid_tables(db, prefix):
    """Maps each GUID to its table. rocpd v3 writes one table per process GUID."""
    rows = db.execute(
        "select name from sqlite_schema where type = 'table' and name like ?",
        (prefix + "%",),
    ).fetchall()
    return {name[len(prefix):]: name for (name,) in rows}


def quoted(name):
    return '"' + name.replace('"', '""') + '"'


def kernel_dispatches(db):
    """Yields (kernel name, duration ns) for every dispatch in every GUID."""
    dispatch_tables = guid_tables(db, "rocpd_kernel_dispatch_")
    symbol_tables = guid_tables(db, "rocpd_info_kernel_symbol_")
    if not dispatch_tables:
        raise SystemExit("The trace has no rocpd_kernel_dispatch table.")
    for guid, dispatch_table in sorted(dispatch_tables.items()):
        symbol_table = symbol_tables.get(guid)
        if symbol_table is None:
            raise SystemExit("No kernel symbol table for GUID " + guid + ".")
        # Optiq names a kernel by its display name, as the timeline does.
        query = (
            "select coalesce(s.display_name, s.kernel_name), d.\"end\" - d.start "
            "from " + quoted(dispatch_table) + " d "
            "join " + quoted(symbol_table) + " s on s.id = d.kernel_id"
        )
        yield from db.execute(query)


def memory_copies(db):
    """Yields the duration in ns of every memory copy in every GUID."""
    for _, table in sorted(guid_tables(db, "rocpd_memory_copy_").items()):
        for (duration,) in db.execute("select \"end\" - start from " + quoted(table)):
            yield duration


class NameStats:
    def __init__(self):
        self.calls = 0
        self.total = 0
        self.shortest = None
        self.longest = None

    def add(self, duration):
        self.calls += 1
        self.total += duration
        self.shortest = duration if self.shortest is None else min(self.shortest, duration)
        self.longest = duration if self.longest is None else max(self.longest, duration)

    def average(self):
        return self.total / self.calls


def kernel_stats(db):
    by_name = {}
    for name, duration in kernel_dispatches(db):
        by_name.setdefault(name, NameStats()).add(duration)
    return by_name


def check_name(label, name):
    return {"label": label, "kind": "name", "name": name}


def check_count(label, value):
    return {"label": label, "kind": "count", "value": value}


def check_duration(label, nanoseconds):
    return {"label": label, "kind": "duration_ns", "value": round(nanoseconds, NANOSECONDS_DIGITS)}


def check_percent(label, percent):
    return {"label": label, "kind": "percent", "value": round(percent, PERCENT_DIGITS)}


def short_name(name):
    """The name a person would type: no argument list or descriptor suffix."""
    return name.split("(")[0].removesuffix(".kd").strip()


def build_questions(db):
    by_name = kernel_stats(db)
    if len(by_name) < 2:
        raise SystemExit("The trace needs at least two kernels to ask about.")
    ranked = sorted(by_name.items(), key=lambda item: item[1].total, reverse=True)
    all_kernel_time = sum(stats.total for stats in by_name.values())
    busiest_name, busiest = ranked[0]
    second_name, second = ranked[1]
    copies = list(memory_copies(db))
    dispatches = sum(stats.calls for stats in by_name.values())

    questions = [
        {
            "id": "kernel-totals",
            "title": "Kernel dispatches and kernel time",
            "question": "How many kernel dispatches does this trace have, and how much "
            "GPU time did all kernels take together?",
            "checks": [
                check_count("kernel dispatches", dispatches),
                check_duration("total kernel time", all_kernel_time),
            ],
        },
        {
            "id": "busiest-kernel",
            "title": "Busiest kernel",
            "question": "Which kernel took the most total GPU time in this trace? Give "
            "its name, how many times it was dispatched, and its total time.",
            "checks": [
                check_name("busiest kernel", busiest_name),
                check_count(short_name(busiest_name) + " dispatches", busiest.calls),
                check_duration(short_name(busiest_name) + " total time", busiest.total),
            ],
        },
        {
            "id": "busiest-kernel-share",
            "title": "Busiest kernel's share of kernel time",
            "question": "What share of all GPU kernel time did the busiest kernel take?",
            "checks": [
                check_percent(
                    short_name(busiest_name) + " share of kernel time",
                    100.0 * busiest.total / all_kernel_time,
                ),
            ],
        },
        {
            "id": "second-kernel",
            "title": "Second kernel by total time",
            "question": "Which kernel ranks second by total GPU time? How many times "
            "was it dispatched, and what was its average duration?",
            "checks": [
                check_name("second kernel", second_name),
                check_count(short_name(second_name) + " dispatches", second.calls),
                check_duration(short_name(second_name) + " average", second.average()),
            ],
        },
        {
            "id": "second-kernel-extremes",
            "title": "Shortest and longest " + short_name(second_name),
            "question": "What were the shortest and the longest single dispatch of the "
            + short_name(second_name)
            + " kernel?",
            "checks": [
                check_duration(short_name(second_name) + " shortest", second.shortest),
                check_duration(short_name(second_name) + " longest", second.longest),
            ],
        },
        {
            "id": "busiest-kernel-longest",
            "title": "Longest " + short_name(busiest_name),
            "question": "How long was the single longest dispatch of "
            + short_name(busiest_name)
            + "?",
            "checks": [
                check_duration(short_name(busiest_name) + " longest", busiest.longest),
            ],
        },
    ]
    if copies:
        questions.append(
            {
                "id": "memory-copies",
                "title": "Memory copies",
                "question": "How many memory copies does this trace have, and how much "
                "time did they take in total?",
                "checks": [
                    check_count("memory copies", len(copies)),
                    check_duration("memory copy time", sum(copies)),
                ],
            }
        )
    questions.append(
        {
            "id": "explain-this-view",
            "title": "Explain this view",
            "question": "",
            "checks": [],
        }
    )

    provenance = {
        "made_by": "src/app/test/ask_optiq/make_answer_key.py",
        "source": "raw rocpd tables, every GUID; kernels named by display_name",
        "kernel_dispatches": dispatches,
        "kernel_names": len(by_name),
        "kernel_time_ns": all_kernel_time,
        "memory_copies": len(copies),
    }
    return questions, provenance


def read_fingerprint(path):
    raw = pathlib.Path(path).read_bytes()
    # PowerShell's > writes UTF-16.
    if raw.startswith((codecs.BOM_UTF16_LE, codecs.BOM_UTF16_BE)):
        printed = json.loads(raw.decode("utf-16"))
    else:
        printed = json.loads(raw.decode("utf-8-sig"))
    fingerprint = printed.get("fingerprint", {})
    for field in ("start_ns", "end_ns", "track_count"):
        if field not in fingerprint:
            raise SystemExit(path + " is not roc-optiq-cli --fingerprint output.")
    if fingerprint["end_ns"] <= fingerprint["start_ns"] or fingerprint["track_count"] <= 0:
        raise SystemExit(path + " records an empty trace.")
    return printed.get("file_name", ""), fingerprint


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--db", required=True, help="The trace the key is for.")
    parser.add_argument(
        "--fingerprint", required=True, help="roc-optiq-cli --fingerprint output for it."
    )
    parser.add_argument("--out", required=True, help="Where to write the key.")
    arguments = parser.parse_args()

    trace_file = pathlib.Path(arguments.db)
    printed_name, fingerprint = read_fingerprint(arguments.fingerprint)
    if printed_name and printed_name != trace_file.name:
        raise SystemExit(
            "The fingerprint is for " + printed_name + ", not " + trace_file.name + "."
        )
    with contextlib.closing(open_read_only(trace_file)) as db:
        questions, provenance = build_questions(db)

    key = {
        "format": KEY_FORMAT,
        "version": KEY_VERSION,
        "trace": {"file_name": trace_file.name, "fingerprint": fingerprint},
        "provenance": provenance,
        "questions": questions,
    }
    with open(arguments.out, "w", encoding="utf-8", newline="\n") as file:
        json.dump(key, file, indent=2, ensure_ascii=False)
        file.write("\n")
    checks = sum(len(question["checks"]) for question in questions)
    print(
        "Wrote " + arguments.out + ": " + str(len(questions)) + " questions, "
        + str(checks) + " checks.",
        file=sys.stderr,
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
