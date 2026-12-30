.. meta::
   :description: ROCm Optiq release notes
   :keywords: ROCm Optiq, release notes, ROCm

***********************************************
ROCm Optiq 1.3.0 release notes
***********************************************

These release notes describe notable changes since the previous ROCm Optiq release.

Release highlights
==================

This release introduces profiler launch, remote file access, and Ask Optiq as Tech Preview features. It also adds track decorators, new ISA View metrics, and roofline and memory chart improvements.

Added
=====

Tech Preview
------------

The functionality of these features might change.

* **Profiler launch**: Launch ROCm Systems Profiler, ROCm Compute Profiler, or ROCprofiler-SDK on the local computer or on a remote host over SSH, and open the resulting trace or analysis data.
* **Remote file access**: Browse and open files on a remote host over SSH, and choose where downloaded files are saved.
* **Ask Optiq**: An AI agent that analyzes ROCm Systems Profiler or ROCprofiler-SDK traces and highlights key performance findings. Ask questions, adjust the trace view, and compare summaries of linked traces in chat. Connects to an OpenAI-compatible endpoint.

Viewing ROCm Systems Profiler traces
------------------------------------

* Track decorators: a colored strip on the left edge of each track shows its track type or process. Change the color mode and width in **Edit** > **Preferences** > **Tracks**.
* Improved timeline rendering performance.

Viewing ROCm Compute Profiler analysis data
-------------------------------------------

* **ISA View** (Tech Preview) can show **Wave occupancy %** and **Active threads %** for instructions and source lines.
* Roofline charts support the L0 cache level.
* The memory chart can show scope bars and arrow groups when the analysis database defines them.

General
-------

* Right-click a project tab to copy the file name or the full path.

Resolved issues
===============

* Updated mbedTLS, SQLite, libssh2, and zlib for security fixes.
* Fixed negative times displaying as very large values.
* Fixed duplicate events and samples on tracks.
* Fixed a hang when saving a trace selection to a folder that doesn't exist.
* Fixed crashes when a trace has an unsupported schema version or fails to load.
* Fixed crashes with traces that contain only counters, and on computers with a single CPU.
* Fixed a large blank area in tables when a filter matches no rows. A message now displays instead.
* Fixed customized keyboard shortcuts being reset to the defaults when **Preferences** is canceled.
* Fixed saved keyboard shortcuts with unknown key names being assigned to the modifier key alone.
* Fixed the mapping between instructions and source lines for inlined code in **ISA View**.
