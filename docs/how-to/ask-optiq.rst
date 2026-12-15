.. meta::
  :description: Learn how to use Ask Optiq, the chat assistant in ROCm Optiq, to ask questions about a trace.
  :keywords: Optiq, ROCm, Ask Optiq, assistant, chat, trace, endpoint, model

.. _ask-optiq:

***************************
Use Ask Optiq in ROCm Optiq
***************************

Ask Optiq is a chat assistant that opens in a panel on the right side of the ROCm Optiq window. You connect it to an OpenAI-compatible endpoint. It answers questions about a ROCm Systems Profiler or ROCprofiler-SDK trace and can also change the view. Ask Optiq sends your questions, and the trace data that it reads to answer them, to that endpoint.

.. note::

   Ask Optiq is in **Tech Preview**, and its functionality might change.

.. note::

   Ask Optiq does not read ROCm Compute Profiler analysis data. When a ROCm Compute Profiler workload is open, the input box shows **Ask Optiq currently reads system traces...**, and questions cannot be sent.

Open Ask Optiq
==============

Open Ask Optiq from **View** > **Ask Optiq**. When a ROCm Systems Profiler or ROCprofiler-SDK trace is open, you can also click the **Ask Optiq** button on the toolbar.

Drag the left edge of the panel to resize it. To hide the panel, click the **X** button in the panel header. The conversation stays, and an answer that is running keeps running.

.. _ask-optiq-setup:

Set up Ask Optiq
================

Ask Optiq needs an endpoint that serves the OpenAI chat completions API and a model that supports tool calling. Ask Optiq uses tool calling to read the trace.

To connect Ask Optiq to an endpoint:

1. Open **Edit** > **Preferences** > **Assistant**.

   Until an endpoint is set, you can also click **Not configured** in the panel header to open the same page.

2. Enter the endpoint details:

   - **URL**: The base address of the endpoint, for example, ``https://api.openai.com/v1``.

     .. note::

        Use an ``https://`` URL for an endpoint on another machine. With an ``http://`` URL to another machine, the **Assistant** page shows an **Unencrypted connection** warning, and when a key is set, questions are not sent and an error appears in the conversation. A server on this machine, such as one at ``http://localhost``, can be used over ``http://``.

   - **Key**: The API key for the endpoint, if the endpoint requires one. To remove a saved key, click **Clear stored key**, and then click **OK**.

3. Click **OK**.
4. In the panel header, click **No model**, and then type the model name and press **Enter**, or select a model from the list. The list appears when the endpoint lists its models.

   For an Azure OpenAI-style endpoint (a URL path of ``/openai``, or one that ends in ``/azure``, ``/azure/engines``, or ``/openai/deployments``), the model name is the deployment name.

There is no default model. Until you set one, the header shows **No model**, and questions are not sent. Changing the URL to a different endpoint clears the model.

Ask a question
==============

Type a question and press **Enter**, or click **Send**. While an answer is running, the input box is locked and **Stop** replaces **Send**. Click **Stop** to end the answer and keep the conversation.

The **Clear the conversation** icon next to the input box clears the conversation for the active trace. If an answer is running on that trace, it stops the answer too.

In an empty conversation, click **Explain this view** for an overview of the trace. After an answer, up to three follow-up questions replace the button. Click one to send it.

Follow an answer in progress
============================

While an answer runs, a status line under the conversation names the step in progress. If a step takes more than a few seconds, the line also shows the elapsed time. If the trace is still loading, Ask Optiq waits for it to finish loading. The answer appears in the conversation when it is complete.

If a request fails, the error stays in the conversation. Send the question again to retry.

Each open trace keeps its own conversation and token counts. Ask Optiq runs one answer at a time. While it answers a question about one trace, the input box for every other open trace shows **Working on** followed by the name of that trace, and you cannot send a question there until that answer ends.

What Ask Optiq can do
=====================

Read a trace
------------

On a ROCm Systems Profiler or ROCprofiler-SDK trace, Ask Optiq reads the data in the trace to answer. It can report:

- An overview of the trace.
- The data in the :ref:`summary-view`, including summarized hardware counters.
- **Top Events** data.
- Individual kernel executions, memory operations, and thread operations, with their durations.
- Tracks, and the counter samples on a track.
- Search results.
- **Event Details** for an event.
- Track statistics.

An answer typically ends with a **Checked:** line that names what Ask Optiq read. Answers come from the model that you connect and can be wrong, so check important findings against the trace.

An overview can draw an activity chart in the conversation: a bar of activity over the whole trace, then up to five of the busiest tracks. Hover over a row to see the track name.

Change the view
---------------

From the chat, Ask Optiq can jump to an event, show or hide panels, switch tabs, change the flow display mode (Chain mode or Fan mode), :ref:`add an annotation <annotation>`, set a bookmark, measure a range in **Measure** mode, and reset the view.

When it cites an event, it moves the :ref:`timeline` there and can turn flow arrows on. Selecting the event loads its details, call stack, and flow arrows. An annotation or a bookmark is kept when you save the project. See :ref:`save-project`.

Compare two runs
================

To compare two runs:

1. Open both traces.
2. Click **Link runs** in the panel header. The menu lists every other open trace.
3. For the trace that you want to link, choose **It is the earlier run (baseline)** or **It is the later run (target)**.

The header then shows **Linked:** with the other trace's name and its role. To remove a link, click **Unlink** in the same menu. **Link runs** is unavailable for ROCm Compute Profiler analysis data.

Ask Optiq can then compare the summaries of the two runs: which kernels, memory operations, and thread operations got faster or slower, the time per call when the call counts differ, and which are new or gone in the later run. A name that one summary groups under **Others** cannot be compared.

.. note::

   A linked trace must be open to be compared. If it is closed, Ask Optiq asks you to open it.

Copy or export the conversation
===============================

Replies are rendered as Markdown. To see the Markdown source of a reply, right-click it and select **Show source**. A link in a reply opens in your browser after you confirm.

Drag to select text in a message, and press **Ctrl** + **C** to copy it. Right-click a message for **Copy**, **Select all**, and **Copy message**. **Copy** copies the selected text and is available only when text is selected in that message. **Copy message** copies the whole message, including the Markdown of a reply.

Next to the input box, the **Copy the conversation** icon puts the whole conversation on the clipboard as Markdown, and the **Export the conversation to a file** icon saves it as a Markdown or plain text file. A chart is written as a line saying a chart was shown.

Model and token counts
======================

The panel header shows the model name and two token counts for the active trace:

- The conversation size, which is an estimate of the tokens in this conversation, shown against a budget of about 30,000 tokens. A ring fills as the conversation grows. The conversation is sent again with every request. Past that budget, ROCm Optiq shortens the oldest trace data that it sends. In a long conversation, it also drops the earliest exchanges.
- The token usage that the endpoint reported, shown as **in** and **out**. It appears once a reply has reported usage.

On a narrow panel, the header hides the token usage first and then the budget. Widen the panel to show them.

Clearing the conversation resets both counts.

Hover over the **Ask Optiq** title in the header to see the model and the endpoint.

Click the model name to change the model, as described in :ref:`ask-optiq-setup`. To change the URL or the key, click **Edit URL and key...** in the same menu. The model you choose is used from the next question. The model cannot be changed while an answer is running.

Saved settings and data
=======================

The endpoint URL and the model name are saved with your :ref:`settings <change-settings>`.

The API key is saved in the OS credential store when you click **OK**, or held in memory for the current session if no credential store is available. A key is sent only to the endpoint it was saved for. Changing the URL to a different host removes the old key.

Annotations and bookmarks you asked for are kept when you save the project (see :ref:`save-project`). Links between runs are saved in the ROCm Optiq configuration.

Conversations and token counts last for the session. Closing a trace discards its conversation and stops an answer that is running on it. Quitting ROCm Optiq discards all conversations.
