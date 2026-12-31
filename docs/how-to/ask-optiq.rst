.. meta::
  :description: Learn how to use Ask Optiq, the chat assistant in ROCm Optiq, to ask questions about a trace.
  :keywords: Optiq, ROCm, Ask Optiq, assistant, chat, trace, endpoint, model

.. _ask-optiq:

************************************************
Ask questions and change the view with Ask Optiq
************************************************

.. note::

   Ask Optiq is in **Tech Preview**, and its functionality might change.

Ask Optiq is a chat assistant that opens in a panel on the right side of the ROCm Optiq window. When connected to an OpenAI-compatible endpoint, it can answer questions about ROCm Systems Profiler or ROCprofiler-SDK traces and change the view. 
To generate responses, Ask Optiq sends your questions and relevant trace data to the configured endpoint.

.. note::

   Ask Optiq does not read ROCm Compute Profiler analysis data. When a ROCm Compute Profiler workload is active, the chat input box shows **Ask Optiq currently reads system traces...**, and questions cannot be sent.

Open Ask Optiq
==============

Open Ask Optiq from **View** > **Ask Optiq**. When a ROCm Systems Profiler or ROCprofiler-SDK trace is open, you can also click the **Ask Optiq** button on the toolbar.

Drag the left edge of the Ask Optiq panel to resize it. To hide the panel, click the **X** icon in the panel header. 
The conversation is preserved, and any response in progress continues uninterrupted.

.. _ask-optiq-setup:

Set up Ask Optiq
================

Ask Optiq requires an endpoint that supports the OpenAI Chat Completions API and a model that supports tool calling.

To connect Ask Optiq to an endpoint:

1. Open **Edit** > **Preferences** > **Assistant**.

   Until an endpoint is set, you can also click the **Not configured** pill in the panel header to open the same page.

2. Enter the endpoint details:

   - **URL**: The base URL of the endpoint, for example, ``https://api.openai.com/v1``.

     .. note::

        Use an ``https://`` URL for an endpoint on another machine. If you use ``http://`` instead, the **Assistant** section shows an **Unencrypted connection** warning, and Ask Optiq does not send questions to the endpoint. 
        For an endpoint on the local machine, you can use ``http://`` (for example, ``http://localhost``).

   - **Key**: The API key for the endpoint, if the endpoint requires one. To remove a saved key, click **Clear stored key**, and then click **OK**.

3. Click **OK**.
4. In the panel header, click the **No model** pill. Enter a model name and press **Enter**, or select a model from the list if the endpoint provides one.

   For an Azure OpenAI-style endpoint (a URL path of ``/openai``, or one that ends in ``/azure``, ``/azure/engines``, or ``/openai/deployments``), the model name is the deployment name.

There is no default model. Until you set one, the header shows the **No model** pill, and questions are not sent. Changing the endpoint URL clears the selected model.

Ask a question
==============

Type a question and press **Enter**, or click **Send**. While an answer is being generated, the input box is disabled and the **Stop** button replaces the **Send** button. 
Click **Stop** to end the answer and keep the conversation.

The **Clear the conversation** icon next to the input box clears the conversation for the active trace. If a response is being generated for that trace, clicking the icon also stops response generation.

In an empty conversation, click **Explain this view** for an overview of the trace. After a response is generated, up to three suggested follow-up questions replace the button. Click one to submit it.

Follow an answer in progress
============================

While a response is being generated, a status line under the conversation shows the current step. The response appears in the conversation when generation is complete. If the trace is still loading, Ask Optiq waits for it to finish.

If a request fails, the error message remains in the conversation. Resend the question to retry.

Each open trace has its own conversation and token counts. Ask Optiq only generates one response at a time. While it generates a response for one trace, the input boxes for all other open traces display **Working on**, followed by that trace's name.

What Ask Optiq can do
=====================

Read a trace
------------

On a ROCm Systems Profiler or ROCprofiler-SDK trace, Ask Optiq reads a trace and answers questions on it. It can report:

- An overview of the trace
- Data in the :ref:`summary-view`, including summarized hardware counters
- **Top Events** data
- Individual kernel executions, memory operations, and thread operations, with their durations
- Tracks, and the counter samples on a track
- Search results
- **Event Details** for an event
- Track statistics

An answer typically ends with a **Checked:** line that identifies what Ask Optiq examined. Answers might not be accurate, so verify important findings against the trace.

A trace overview includes an activity chart. The top bar shows activity across the whole trace. Below it, up to five of the busiest tracks appear as rows, each labeled with its track ID, such as ``t12``. Hover over a row to see the track name.

Change the view
---------------

From the chat, Ask Optiq can jump to an event, show or hide panels, switch tabs, change the flow display mode (from **Chain** to **Fan** mode or vice versa), :ref:`add an annotation <annotation>`, set a bookmark, measure a range in **Measure** mode, and reset the view.

When Ask Optiq cites an event, it selects the event and moves the :ref:`timeline` there. It can also turn flow arrows on. Annotations and bookmarks are preserved when you save the project. See :ref:`save-project`.

Compare two runs
================

To compare two runs:

1. Open both traces.
2. Click **Link runs** in the panel header. The menu lists the other open ROCm Systems Profiler and ROCprofiler-SDK traces.
3. For the trace that you want to link, choose **It is the earlier run (baseline)** or **It is the later run (target)**.

The header then shows **Linked:** with the other trace's name and its role. To remove a link, click **Unlink** next to that trace's name in the same menu. **Link runs** is unavailable for ROCm Compute Profiler analysis data.

Ask Optiq can then compare the summaries of the two runs to identify which kernels, memory operations, and thread operations became faster or slower, and which were added or removed in the later run. 
Operations grouped under **Others** in either summary cannot be compared.

.. note::

   When comparing traces:

   - Ask Optiq cannot read side-by-side comparison tabs. Open each trace in a separate tab, and then link them.
   - Both traces must remain open for comparison. If a linked trace is closed, Ask Optiq prompts you to reopen it.

Copy or export the conversation
===============================

Responses are displayed as Markdown. To view the Markdown source of a
response, right-click it and select **Show source**. To open a link in
a response, click the link and confirm that you want to open it in your
browser.

To copy part of a response, select the text and press **Ctrl** + **C**,
or right-click the selection and choose **Copy**. To select the entire
response, right-click it and choose **Select all**. Alternatively,
choose **Copy message** from the right-click menu to copy the entire
response in Markdown format.

To copy the entire conversation in Markdown format, click the
**Copy the conversation** icon next to the input box. To save the
conversation as a Markdown file, click the **Export the conversation
to a file** icon. Charts in the conversation are replaced with text
indicating that a chart was displayed.

Model and token counts
======================

The panel header displays the model name and two token counts for the active trace:

- **Conversation size:** The estimated number of tokens in the conversation,
  shown against a budget of approximately 30,000 tokens. A ring fills as
  the conversation grows. The conversation is resent with every request.
  When the budget is exceeded, ROCm Optiq shortens the oldest trace data
  included in the request. In long conversations, Ask Optiq also drops
  the earliest exchanges.
- **Token usage:** The input and output token counts reported by the
  endpoint, displayed as **in** and **out**. These counts appear after
  the endpoint first reports token usage.

When the Ask Optiq panel becomes too narrow, the header hides the token usage
first, followed by the conversation budget. Widen the panel to display
them again.

Click the model name to change the model, as described in :ref:`ask-optiq-setup`. To change the URL or the key, click **Edit URL and key...** in the same pull-down menu. The model you choose is used for the next question. The model cannot be changed while an answer is being generated. 

Saved settings and data
=======================

The endpoint URL and the model name are saved in your :ref:`settings <change-settings>` for **Assistance**.

The API key is saved in the OS credential store, or held in memory for the current session if no credential store is available. A key is sent only to the endpoint it was saved for. 
Changing the endpoint URL removes the stored key.

Links between runs are saved in the ROCm Optiq configuration. They reappear when you open both traces again.

Conversations and token counts are retained throughout the session. Closing a trace discards its conversation and stops any response in progress. Quitting ROCm Optiq discards all conversations.
