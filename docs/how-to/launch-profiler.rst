.. meta::
  :description: Learn how to launch ROCm Systems Profiler, ROCm Compute Profiler, and ROCprofiler-SDK from ROCm Optiq, on the local computer or on a remote host over SSH.
  :keywords: Optiq, ROCm, profiler, launch, remote, SSH, rocprof-sys, rocprof-compute, rocprofv3, trace, analysis

.. _launch-profiler:

*********************************
Launch a profiler from ROCm Optiq
*********************************

.. note::

   Launching a profiler from ROCm Optiq (on a remote host or on the local computer) is in **Tech Preview**, and its functionality might change.

ROCm Optiq can launch ROCm Systems Profiler, ROCm Compute Profiler, or ROCprofiler-SDK from the **Launch Profiler** window, on the computer where ROCm Optiq is installed (local run), or on a remote Linux host over SSH. ROCm Optiq shows the profiler output while the run is in progress and can open the resulting trace or analysis data file. For a remote run, ROCm Optiq downloads the file first.

Prerequisites
=============

- The profiler tool you want to use (ROCm Systems Profiler, ROCm Compute Profiler, or ROCprofiler-SDK) is installed on the host where it will run.
- For a remote run, you have SSH access to a POSIX host, with a user account that has permission to run the profiler tool and the target program.

.. _ssh-connection:

Set up an SSH connection for remote profiling
=============================================

To launch a profiler tool on a remote host, you need an SSH connection. Skip this section for a local run.

1. Select **File** > **Launch Profiler...**.
2. Under **Where to run**, select **Remote (SSH)** for **Run on**.
3. Click the button next to **Connection**. The button is labeled **Configure** until you select a connection. The **Remote Settings** dialog opens.
4. Enter the **Host**, the **Port** (the default is 22), and the **User**. Optionally, enter a **Name** for the connection.
5. Optional: Under **Authentication**, enter a **Password**, or the path of an **SSH key** and its **Passphrase**.

   If you leave these fields blank, ROCm Optiq tries ssh-agent and the keys in ``~/.ssh``, and prompts for a password when the server requires one.

6. Optional: Click **Test connection**.
7. Click **Save**.

The first time you connect to a host, the **SSH Host Key** dialog shows the host and its key fingerprint. Verify the fingerprint, and then click **Trust and connect** to add the key to ``~/.ssh/known_hosts``. If the dialog reports that the key is different from last time and you were not expecting a change, click **Cancel**.

ROCm Optiq saves passwords and passphrases in the operating system credential store (Windows Credential Manager, macOS Keychain, or the Secret Service on Linux), not in its settings files. If no credential store is available, ROCm Optiq prompts for them each time you connect.

Saved connections are also available from **File** > **Open Remote...** for opening remote trace files; see :ref:`open-remote-trace`.

.. _profiler-tool-locations:

Set the profiler tool locations
===============================

By default, ROCm Optiq finds the profiler tools as follows:

- **Remote run**: ROCm Optiq invokes the tool by name, so the tool must be on the ``PATH`` of the SSH shell.
- **This machine** (local run): ROCm Optiq searches the ``bin`` folder of the **Python Venv** (if set), then ``$ROCM_PATH/bin`` (``/opt/rocm/bin`` on Linux if ``$ROCM_PATH`` isn't set), and then ``PATH``.

If the tool isn't in those locations, or if the profiler tool requires a Python virtual environment, set the locations manually:

1. Select **File** > **Launch Profiler...** and under **Where to run**, click **Environment**.
2. Set the following:

   - **Tools Directory**: The absolute path of the folder that contains the profiler executables, for example ``/opt/rocm/bin``. When you set it, ROCm Optiq looks for the tool only in this folder.
   - **Python Venv**: The absolute path of a Python virtual environment that contains ``bin/activate``. ROCm Optiq activates it before it runs the profiler. A run on Windows ignores this setting.

3. Click **Save**.

ROCm Optiq stores these settings separately for the local computer and for each SSH connection.

Configure and launch a run
==========================

1. Select **File** > **Launch Profiler...**.
2. Under **Where to run**, select **This machine** or **Remote (SSH)** for **Run on**. For **Remote (SSH)**, make sure that a connection is selected. See :ref:`ssh-connection`.
3. In the toolbar, select the **Profiler** and the **Tool**. See the table that follows.
4. Under **Target**, enter the **Program**, its **Arguments**, and the **Output folder**. Click **Browse** to select a path. The paths are on the machine that runs the profiler: the local computer for **This machine**, or the remote host for **Remote (SSH)**. For a local run, **Program** can also be the name of a program on your ``PATH``.
5. Under **Profiling Options**, set the collection options for the selected profiler.
6. Optional: Under **Arguments & Environment**, add profiler command-line arguments and environment variables.
7. Review the **Command Preview**, which shows the command that ROCm Optiq runs. Resolve any configuration errors that are listed at the bottom of the window.
8. When the status shows **Ready to launch**, click **Launch Profiler**.

To open the trace or analysis data when the run finishes, keep **Open the trace automatically when profiling finishes** selected. It is selected by default.

.. list-table::
   :header-rows: 1
   :widths: 18 18 24 40

   * - Profiler
     - Tool
     - Command
     - Profiling options
   * - ROCm Systems Profiler
     - **Run**, **Sample**, or **Instrument**
     - ``rocprof-sys-run``, ``rocprof-sys-sample``, or ``rocprof-sys-instrument``
     - **Preset**, for example ``balanced``, ``trace-gpu``, or ``detailed``. **OUTPUT FORMAT**: **Perfetto trace** and **ROCpd database**. **TRACE WINDOW**: **Delay (s)**, **Duration (s)**, and **Region**. Click **Advanced** for sampling, ROCm, Perfetto, process, parallelism, and logging options.
   * - ROCm Compute Profiler
     - **Profile** or **Analyze**
     - ``rocprof-compute profile`` or ``rocprof-compute analyze``
     - **Profile**: **Overwrite**, **Roofline**, and **PC sampling** (experimental). **Analyze**: **ROCpd database**.
   * - ROCprofiler-SDK
     - **rocprofv3**
     - ``rocprofv3``
     - **Trace**: **Runtime Trace** (default), **System Trace**, or a custom selection. **Counters**. **TRACE WINDOW**: **Delay**, **Duration**, **Repeat**, and **Unit**.

Notes for each profiler:

- **ROCm Systems Profiler**: Keep **ROCpd database** on. ROCm Optiq opens the ``.db`` trace that the profiler reports in its output. A preset locks the detailed settings that it controls. Select **none** to edit them. Presets don't apply to the **Instrument** tool.
- **ROCm Compute Profiler**: Profiling takes two runs. **Profile** writes a workload folder and no analysis database. The run output reports the folder as ``Output directory:``. Then select **Analyze**, set **Workload** to that folder, keep **ROCpd database** on, and launch again. This run creates a database that ROCm Optiq can open.
- **ROCprofiler-SDK**: Enter **Counters** as a comma-separated or space-separated list, for example ``SQ_WAVES, TCC_MISS``. To limit collection to a time window, turn on **Enabled** under **TRACE WINDOW**.

Monitor the run and open the results
====================================

After you click **Launch Profiler**, the window shows the command, the live profiler output, the elapsed time, and the run status. The status is **Running** for a local run. For a remote run, the status shows **Connecting**, **Authenticating**, and **Profiling**, and then **Downloading** while the file downloads. The run ends as **Completed**, **Failed**, or **Cancelled**.

- To stop the run, click **Cancel**.
- If **Open the trace automatically when profiling finishes** is selected, ROCm Optiq opens the resulting file when the run completes. Otherwise, click **Open Trace**.
- To stop a trace download, click **Cancel** in the **Remote Trace Download** dialog. To download the trace again, click **Open Trace**.
- ROCm Optiq saves downloaded files under the **Remote trace location** in **Edit** > **Preferences** > **Other**. The default is the ``ROCm-Optiq`` folder in your ``Downloads`` folder. A local run opens the file from its output folder and doesn't download it.
- Closing the **Launch Profiler** window doesn't stop the run. ROCm Optiq notifies you when the run finishes. To return to the output, select **File** > **Launch Profiler...**, and then click **View Last Run**.
- To change the settings, click **Back to Configuration**. To repeat the run, click **Run Again**.

Save a configuration
====================

To reuse a setup, click **Save** next to **Saved config**, and then name the configuration. A saved configuration stores the profiler, tool, target, options, arguments, and **Run on** selection, including the SSH connection. It doesn't store the **Environment** settings.

To update a saved configuration, change the settings and click **Save**. Click **More...** to save a copy, delete the configuration, or reset the options to their defaults.

Troubleshooting
===============

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - Message or symptom
     - Action
   * - The status shows **Configuration error**.
     - Read the message at the bottom of the window. Enter the missing **Program** or **Output folder**, or select an SSH connection that has a host and a user.
   * - ``SSH connection failed.``
     - Check the host, the port, and the network access to the remote host. Use **Test connection** in **Remote Settings**.
   * - ``SSH authentication failed.``
     - Check the user, password, SSH key, and passphrase.
   * - The run fails, and the output reports that the profiler command wasn't found.
     - Set **Tools Directory** in **Environment**, or add the profiler tools to the ``PATH`` of the remote host.
   * - ``<tool> was not found`` appears under **Where to run**.
     - Install the ROCm profiler tools on the local computer, or click **Environment** and set **Tools Directory** to the folder that contains them. If **Tools Directory** is already set, correct it or clear it.
   * - ``The trace file could not be located in the profiler output.``
     - Open the file from the output folder. For a remote run, select **File** > **Open Remote...**. For a local run, select **File** > **Open**. For ROCm Systems Profiler or ROCm Compute Profiler **Analyze**, make sure that **ROCpd database** is on.
   * - ``Trace download failed``
     - Click **Open Trace** to download the file again.
   * - ``No response from the remote host for 10 seconds``
     - The connection dropped during the run. Check the network, and then launch again.
