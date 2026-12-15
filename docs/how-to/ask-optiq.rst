.. meta::
  :description: Learn how to use Ask Optiq, the chat assistant in ROCm Optiq, to ask questions about a trace.
  :keywords: Optiq, ROCm, Ask Optiq, assistant, chat, trace, endpoint, model

.. _ask-optiq:

***************************
Use Ask Optiq in ROCm Optiq
***************************

Ask Optiq is a chat assistant that opens in a panel on the right of the open trace. You connect it to an OpenAI-compatible endpoint. It answers questions about a ROCm Systems Profiler or ROCprofiler-SDK trace and can also change the view. Ask Optiq sends your questions, and the trace data that it reads to answer them, to that endpoint.

.. note::

   Ask Optiq is in **Tech Preview**, and its functionality might change.

Open Ask Optiq
==============

Open Ask Optiq from **View** > **Ask Optiq**. On a system trace, you can also click the **Ask Optiq** button on the toolbar.

Drag the left edge of the panel to resize it. Closing the panel hides it. The conversation stays, and an answer that is running keeps running.

Set up Ask Optiq
================

To connect Ask Optiq to an endpoint:

1. Open **Edit** > **Preferences** > **Assistant**. Until an endpoint is set, the panel header shows **Not configured**. Click it to open the same page.
2. Enter the endpoint details:

   - **URL**: The base address of the endpoint, for example, ``https://api.openai.com/v1``.
   - **Key**: The API key for the endpoint. It is saved in the OS credential store when you click **OK**, or held in memory for the current session if no credential store is available. A key is sent only to the endpoint it was saved for. Changing the URL to a different host removes the old key. To remove a saved key, click **Clear stored key**, and then click **OK**.

3. Click **OK**.
4. After the URL is saved, set the model in the panel header: click **No model**, and then type the model name or select a model from the list, which appears when the endpoint lists its models.

There is no default model. Until you set one, the header shows **No model**, and questions are not sent. Changing the URL to a different endpoint clears the model.

.. note::

   Use an ``https://`` URL for an endpoint on another machine. With an ``http://`` URL to another machine, the **Assistant** page shows an **Unencrypted connection** warning, and when a key is set, questions are not sent and an error appears in the conversation. A server on this machine, such as one at ``http://localhost``, can be used over ``http://``.

Ask a question
==============

Type a question and press **Enter**, or click **Send**. While an answer is running, the input is locked and **Stop** replaces **Send**. Click **Stop** to end the answer and keep the conversation.

The trash icon next to the input clears the conversation for the trace you are looking at. If an answer is running on that trace, it stops the answer too.

On an empty conversation, click **Explain this view** for an overview of the trace. After an answer, up to three follow-up questions replace the button. Click one to send it.

While an answer runs
====================

While an answer runs, a status line under the conversation names the step in progress. If a step takes more than a few seconds, the line also shows the elapsed time. If the trace is still loading, Ask Optiq waits for it to finish loading. The answer appears in the conversation when it is complete.

If a request fails, the error stays in the conversation. Send the question again to retry.

Ask Optiq runs one answer at a time. While it answers a question about one trace, the input for every other open trace shows **Working on** followed by the name of that trace, and you cannot send a question there until that answer ends.

Ask Optiq for ROCm Systems Profiler and ROCprofiler-SDK traces
==============================================================

Read a trace
------------

On a ROCm Systems Profiler or ROCprofiler-SDK trace, Ask Optiq answers from the timeline. It can report the overview, the Summary, top events, individual kernel, memory, and thread events and their durations, summarized hardware counters, tracks, search results, counter samples, event details, and track statistics. An answer typically ends with a **Checked:** line that names what Ask Optiq read.

An overview can draw an activity chart in the conversation: a bar of activity over the whole trace, then up to five of the busiest tracks. Hover a row to see the track name.

Change the view
---------------

From the chat, Ask Optiq can jump to an event, show or hide panels, switch tabs, change the flow render style, add an annotation, set a bookmark, measure a range, and reset the view.

When it cites an event, it moves the timeline there and can turn that event's flow arrows on. Selecting the event loads its details, call stack, and flow arrows. Every other change happens only when you ask for it. An annotation or a bookmark is saved with the project.

.. note::

   Ask Optiq for ROCm Compute Profiler analysis data is experimental and is available only when ROCm Optiq is built from source with the feature enabled. On a ROCm Compute Profiler workload, the input shows **Ask Optiq currently reads system traces...**, and questions cannot be sent.

More than one trace
===================

Each open trace keeps its own conversation and token counts. Closing a trace discards its conversation and stops an answer that is running on it.

To compare two runs:

1. Open both system traces.
2. Click **Link runs** in the panel header. The menu lists every other open system trace.
3. For the trace that you want to link, choose **It is the earlier run (baseline)** or **It is the later run (target)**.

The header then shows **Linked:** with the other trace's name and its role. To remove a link, click **Unlink** in the same menu. **Link runs** is unavailable on compute workloads.

Ask Optiq can then compare their summaries: which names got faster or slower, the time per call when the call counts differ, and names that are new, gone, or hidden in one summary.

.. note::

   A linked trace must be open to be compared. If it is closed, Ask Optiq asks you to open it.

The conversation
================

Replies are rendered as Markdown. To see the Markdown source of a reply, right-click it and select **Show source**. A link in a reply opens in your browser after you confirm.

Drag to select text in a message, and press **Ctrl** + **C** to copy it. Right-click a message for **Copy**, **Select all**, and **Copy message**. **Copy** copies the selected text and is available only when text is selected in that message. **Copy message** copies the whole message, including the Markdown of a reply.

Next to the input, the *copy* icon puts the whole conversation on the clipboard as Markdown, and the *export* icon saves it as a Markdown or plain text file. A chart is written as a line saying a chart was shown.

Model and token counts
======================

The panel header shows the model name and two token counts for the trace you are looking at.

- The first count is an estimate of the size of this conversation, which is sent again with every request. A ring shows how full it is against a budget of about 30,000 tokens. Past that budget, ROCm Optiq drops the earliest exchanges and the oldest trace data from what it sends to the endpoint.
- The second count is the token usage that the endpoint reported, as input and output. It appears once a reply has reported usage.

Clearing the conversation resets both counts.

Hover the **Ask Optiq** title in the header to see the model and the endpoint.

Click the model name to change the model. Type a name, or select a model from the list when the endpoint lists its models. To change the URL or the key, click **Edit URL and key...** in the same menu. The model you choose is used from the next question. The model cannot be changed while an answer is running.

What is remembered
==================

The endpoint URL and the model name are saved with your settings. The API key is saved in the OS credential store, when one is available.

Annotations and bookmarks you asked for are saved with the project. Links between runs are saved in the ROCm Optiq configuration. Conversations and token counts last for the session. Closing a trace discards its conversation, and quitting ROCm Optiq discards them all.
