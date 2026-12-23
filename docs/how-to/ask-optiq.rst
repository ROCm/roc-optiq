.. meta::
  :description: Learn how to use Ask Optiq, the chat assistant in ROCm Optiq, to ask questions about a trace.
  :keywords: Optiq, ROCm, Ask Optiq, assistant, chat, trace, endpoint, model

.. _ask-optiq:

************************************************
Ask questions and change the view with Ask Optiq
************************************************

.. Important::

   Ask Optiq is in **Tech Preview**, and its functionality might change.

Ask Optiq is a chat assistant that opens in a panel on the right side of the ROCm Optiq window. You connect it to an OpenAI-compatible endpoint. It answers questions about a ROCm Systems Profiler or ROCprofiler-SDK trace and can also change the view. Ask Optiq sends your questions and the trace data that it reads to answer them to that endpoint.

.. note::

   Ask Optiq does not read ROCm Compute Profiler analysis data. When a ROCm Compute Profiler workload is active, the input box shows **Ask Optiq currently reads system traces...**, and questions cannot be sent.

Open Ask Optiq
==============

Open Ask Optiq from **View** > **Ask Optiq**. When a ROCm Systems Profiler or ROCprofiler-SDK trace is open, you can also click the **Ask Optiq** button on the toolbar.

Drag the left edge of the panel to resize it. To hide the panel, click the **X** button in the panel header. The conversation stays, and an answer that is running keeps running.

.. _ask-optiq-setup:

Set up Ask Optiq
================

Ask Optiq needs an endpoint that serves the OpenAI chat completions API and a model that supports tool calling.

To connect Ask Optiq to an endpoint:

1. Open **Edit** > **Preferences** > **Assistant**.

   Until an endpoint is set, you can also click **Not configured** in the panel header to open the same page.

2. Enter the endpoint details:

   - **URL**: The base address of the endpoint, for example, ``https://api.openai.com/v1``.

     .. note::

        Use an ``https://`` URL for an endpoint on another machine. If you use ``http://`` there, the **Assistant** page shows an **Unencrypted connection** warning, and Ask Optiq does not send questions when a key is set. A server on this machine, such as ``http://localhost``, can use ``http://``.

   - **Key**: The API key for the endpoint, if the endpoint requires one. To remove a saved key, click **Clear stored key**, and then click **OK**.

3. Click **OK**.
4. In the panel header, click **No model**, and then type the model name and press **Enter**, or select a model from the list. The list appears when the endpoint lists its models.

   For an Azure OpenAI-style endpoint (a URL path of ``/openai``, or one that ends in ``/azure``, ``/azure/engines``, or ``/openai/deployments``), the model name is the deployment name.

There is no default model. Until you set one, the header shows **No model**, and questions are not sent. Changing the address or path of the URL clears the model.

Ask a question
==============

Type a question and press **Enter**, or click **Send**. While an answer is running, the input box is locked and **Stop** replaces **Send**. Click **Stop** to end the answer and keep the conversation.

The **Clear the conversation** icon next to the input box clears the conversation for the active trace. If an answer is running on that trace, it stops the answer too.

In an empty conversation, click **Explain this view** for an overview of the trace. After an answer, up to three follow-up questions replace the button. Click one to send it.

Follow an answer in progress
============================

While an answer runs, a status line under the conversation names the step in progress. The answer appears in the conversation when it is complete. If the trace is still loading, Ask Optiq waits for it to finish.

If a request fails, the error stays in the conversation. Send the question again to retry.

Each open trace keeps its own conversation and token counts. Ask Optiq runs one answer at a time. While it answers a question about one trace, the input box for every other open trace shows **Working on** followed by that trace's name.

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

An answer typically ends with a **Checked:** line that names what Ask Optiq read. Ask Optiq uses the model that you configure to generate answers. Answers can be inaccurate, so verify important findings in the trace.

An overview answer includes an activity chart. The top bar shows activity across the whole trace. Below it, up to five of the busiest tracks appear as rows, each labeled with its track ID, such as ``t12``. Hover over a row to see the track name.

Change the view
---------------

From the chat, Ask Optiq can jump to an event, show or hide panels, switch tabs, change the flow display mode (Chain mode or Fan mode), :ref:`add an annotation <annotation>`, set a bookmark, measure a range in **Measure** mode, and reset the view.

When it cites an event, it selects the event and moves the :ref:`timeline` there. It can also turn flow arrows on. An annotation or a bookmark is kept when you save the project. See :ref:`save-project`.

Compare two runs
================

To compare two runs:

1. Open both traces.
2. Click **Link runs** in the panel header. The menu lists the other open ROCm Systems Profiler and ROCprofiler-SDK traces.
3. For the trace that you want to link, choose **It is the earlier run (baseline)** or **It is the later run (target)**.

The header then shows **Linked:** with the other trace's name and its role. To remove a link, click **Unlink** next to that trace's name in the same menu. **Link runs** is unavailable for ROCm Compute Profiler analysis data.

Ask Optiq can then compare the summaries of the two runs: which kernels, memory operations, and thread operations got faster or slower, and which are new or gone in the later run. A name that one summary groups under **Others** cannot be compared.

.. note::

   Ask Optiq does not read a side-by-side compare tab. Open each trace on its own tab, and then link them.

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

Click the model name to change the model, as described in :ref:`ask-optiq-setup`. To change the URL or the key, click **Edit URL and key...** in the same menu. The model you choose is used from the next question. The model cannot be changed while an answer is running.

Saved settings and data
=======================

The endpoint URL and the model name are saved with your :ref:`settings <change-settings>`.

The API key is saved in the OS credential store when you click **OK**, or held in memory for the current session if no credential store is available. A key is sent only to the endpoint it was saved for. Changing the URL to a different host removes the old key.

Links between runs are saved in ROCm Optiq configuration. They reappear when you open both traces again.

Conversations and token counts last for the session. Closing a trace discards its conversation and stops an answer that is running on it. Quitting ROCm Optiq discards all conversations.
