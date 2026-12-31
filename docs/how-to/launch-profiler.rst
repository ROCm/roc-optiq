.. meta::
  :description: Learn how to launch ROCm Systems Profiler, ROCm Compute Profiler, and ROCprofiler-SDK from ROCm Optiq, on the local computer or on a remote host over SSH.
  :keywords: Optiq, ROCm, profiler, launch, remote, SSH, rocprof-sys, rocprof-compute, rocprofv3, trace, analysis

.. _launch-profiler:

*****************************************
Launch the ROCm profilers from ROCm Optiq
*****************************************

You can run the ROCm profilers (ROCm Systems Profiler, ROCm Compute Profiler, and ROCprofiler-SDK) from the **Launch Profiler** window, either on a remote Linux host over SSH or on the local computer, where ROCm Optiq is installed. A run on the local computer is a *local run* and requires Linux. ROCm Optiq shows the profiler output while the run is in progress, and it can open the resulting trace or analysis data file. For a remote run, ROCm Optiq downloads the file first.

.. note::

   Launching a profiler from ROCm Optiq, on a remote host or on the local computer, is in **Tech Preview**, and its functionality might change.

Prerequisites
=============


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
- The ROCm profiler tools that you want to use are installed on the computer where the profiler runs.
- For a remote run, you have SSH access to a host that provides a POSIX shell, with a user account that can run the profiler and the program to profile.

Open the Launch Profiler window

In ROCm Optiq, select **File** > **Launch Profiler...**. The steps in the following sections use this window.

.. _ssh-connection:

Set up an SSH connection

Skip this section for a local run.

1. In the **Launch Profiler** window, under **Where to run**, select **Remote (SSH)** for **Run on**.
2. Click the button next to **Connection**, which shows **Configure** until you select a connection. The **Remote Settings** dialog opens.
3. Enter the **Host**, the **Port** (the default is 22), and the **User**. Optionally, enter a **Name** for the connection.
4. Optional: Under **Authentication**, enter a **Password**, or the path of an **SSH key** and its **Passphrase**.

   If you leave these fields blank, ROCm Optiq tries ssh-agent and the keys in ``~/.ssh``, and prompts for a password when the server requires one.

5. Optional: Click **Test connection**.
6. Click **Save**.

The first time you connect to a host, the **SSH Host Key** dialog shows the host and its key fingerprint. Verify the fingerprint, and then click **Trust and connect** to add the key to ``~/.ssh/known_hosts``. If the dialog reports that the key is different from last time and you did not expect a change, click **Cancel**.

ROCm Optiq saves passwords and passphrases in the operating system credential store (Windows Credential Manager, macOS Keychain, or the Secret Service on Linux), not in its settings files. If no credential store is available, ROCm Optiq prompts for them each time you connect.

Saved connections are also available from **File** > **Open Remote...**. See :ref:`open-remote-trace`.

.. _profiler-tool-locations:

Set the profiler tool locations
===============================

By default, ROCm Optiq finds the profiler tools as follows:

- **Remote run**: ROCm Optiq runs the tool by its name, so the tool must be on the ``PATH`` of the SSH shell.
- **This machine** (local run): ROCm Optiq searches the ``bin`` folder of the **Python Venv** (if set), then ``$ROCM_PATH/bin`` (``/opt/rocm/bin`` if ``ROCM_PATH`` isn't set), and then ``PATH``.

If the tool isn't in those locations, or if the profiler needs a Python virtual environment, set the locations manually:

1. Under **Where to run**, click **Environment**.
2. Set the following:

   - **Tools Directory**: The absolute path of the folder that contains the profiler executables, for example ``/opt/rocm/bin``. When you set it, ROCm Optiq looks for the tool only in this folder.
   - **Python Venv**: The absolute path of a Python virtual environment that contains ``bin/activate``. ROCm Optiq activates it before it runs the profiler.

3. Click **Save**.

ROCm Optiq stores these settings separately for the local computer and for each SSH connection.

Configure and launch a run
==========================

In the **Launch Profiler** window, set **Run on** under **Where to run**, and set **Profiler** and **Tool** in the toolbar. Then choose the same options in the following selector to see the remaining steps.

.. selector:: Run on
   :key: runon

   .. selector-option:: This machine
      :value: local
      :default:
      :width: 6

   .. selector-option:: Remote (SSH)
      :value: remote
      :width: 6

.. selector:: Profiler
   :key: profiler

   .. selector-option:: ROCm Systems Profiler
      :value: sys
      :default:
      :width: 4

   .. selector-option:: ROCm Compute Profiler
      :value: compute
      :width: 4

   .. selector-option:: ROCprofiler-SDK
      :value: sdk
      :width: 4

.. selector:: Tool
   :key: tool
   :show-cond: profiler=sys

   .. selector-option:: Run
      :value: run
      :default:
      :width: 4

   .. selector-option:: Sample
      :value: sample
      :width: 4

   .. selector-option:: Instrument
      :value: instrument
      :width: 4

.. selector:: Tool
   :key: tool
   :show-cond: profiler=compute

   .. selector-option:: Profile
      :value: profile
      :default:
      :width: 6

   .. selector-option:: Analyze
      :value: analyze
      :width: 6

.. selector:: Tool
   :key: tool
   :show-cond: profiler=sdk

   .. selector-option:: rocprofv3
      :value: rocprofv3
      :default:
      :width: 12

.. selected-content:: tool=run
   :heading: ROCm Systems Profiler: Run
   :heading-level: 3

   These steps run ``rocprof-sys-run``.

.. selected-content:: tool=sample
   :heading: ROCm Systems Profiler: Sample
   :heading-level: 3

   These steps run ``rocprof-sys-sample``.

.. selected-content:: tool=instrument
   :heading: ROCm Systems Profiler: Instrument
   :heading-level: 3

   These steps run ``rocprof-sys-instrument``.

.. selected-content:: tool=profile
   :heading: ROCm Compute Profiler: Profile
   :heading-level: 3

   These steps run ``rocprof-compute profile``. This is the first of the two runs that are needed to get analysis data.

.. selected-content:: tool=analyze
   :heading: ROCm Compute Profiler: Analyze
   :heading-level: 3

   These steps run ``rocprof-compute analyze``. This is the second of the two runs that are needed to get analysis data. Run **Profile** first.

.. selected-content:: tool=rocprofv3
   :heading: ROCprofiler-SDK: rocprofv3
   :heading-level: 3

   These steps run ``rocprofv3``.

.. selected-content:: runon=local

   .. note::

      Local runs are supported only on Linux. On Windows and macOS, use **Remote (SSH)**.

.. selected-content:: runon=remote

   .. note::

      Under **Where to run**, make sure that **Connection** shows the connection that you want to use. If it shows **Configure**, see :ref:`ssh-connection`.

1. Under **Target**, set the following:

   .. selected-content:: runon=remote tool=run tool=sample tool=instrument tool=profile tool=rocprofv3

      - **Program**: The path of the program to profile, on the remote host.
      - **Arguments**: Optional. The command-line arguments of the program.
      - **Output folder**: The folder for the results, on the remote host.

   .. selected-content:: runon=local tool=run tool=sample tool=instrument tool=profile tool=rocprofv3

      - **Program**: The path of the program to profile, or the name of a program on your ``PATH``.
      - **Arguments**: Optional. The command-line arguments of the program.
      - **Output folder**: The folder for the results.

   .. selected-content:: tool=analyze

      - **Workload**: The workload folder that the **Profile** run created. The output of that run shows the folder after ``Output directory:``.

   .. selected-content:: tool=run tool=sample tool=instrument tool=analyze tool=rocprofv3

      - **Open the trace automatically when profiling finishes**: Keep this option selected to open the results when the run finishes.

2. Under **Profiling Options**, set the following:

   .. selected-content:: tool=run tool=sample

      - **Preset**: Optional. A built-in group of settings, for example ``balanced``, ``trace-gpu``, or ``detailed``. A preset locks the settings that it controls. To edit them, set **Preset** to **none**.

   .. selected-content:: tool=instrument

      - **Preset**: Select **none**. Presets don't apply to the **Instrument** tool.

   .. selected-content:: profiler=sys

      - **OUTPUT FORMAT**: Keep **ROCpd database** on. It creates the ``.db`` trace that ROCm Optiq opens.
      - **TRACE WINDOW**: Optional. To trace only part of the run, set **Delay (s)**, **Duration (s)**, or **Region**.

   .. selected-content:: tool=run tool=sample

      - **Advanced**: Optional. Click to set sampling, ROCm, Perfetto, process, parallelism, and logging options.

   .. selected-content:: tool=instrument

      - **Advanced**: Optional. Click to set sampling, ROCm, Perfetto, process, parallelism, and logging options. To choose which functions to instrument, use the **Instrument** tab.

   .. selected-content:: tool=profile

      - **Overwrite**: Optional. Turn on to allow an output folder that isn't empty.
      - **Roofline**: **Enabled** (default), **Roofline Only**, or **Disabled**.
      - **PC sampling** (experimental): **Disabled** (default), **Stochastic**, or **Host trap**. Performance counters aren't collected when PC sampling is on.

   .. selected-content:: tool=analyze

      - **Analysis database**: Keep this option on. It creates the analysis database that ROCm Optiq opens.

   .. selected-content:: tool=rocprofv3

      - **Trace**: **Runtime Trace** (default), **System Trace**, **None**, or a custom selection.
      - **Counters**: Optional. A comma-separated or space-separated list, for example ``SQ_WAVES, TCC_MISS``.
      - **TRACE WINDOW**: Optional. To collect data only during a time window, turn on **Enabled**, and then set **Delay**, **Duration**, **Repeat**, and **Unit**.

3. Optional: Under **Arguments & Environment**, add profiler command-line arguments and environment variables.
4. Review the **Command Preview**, which shows the command that ROCm Optiq runs. Resolve any configuration errors that are listed at the bottom of the window.
5. When the status shows **Ready to launch**, click **Launch Profiler**.

.. selected-content:: tool=profile

   When the run finishes, copy the workload folder path that the output shows after ``Output directory:``. Click **Back to Configuration**, and then set **Tool** to **Analyze**. To see the steps for creating the analysis database, choose **Analyze** in the selector above.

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
     - On Windows or macOS, select **Remote (SSH)** for **Run on**. On Linux, install the ROCm profiler tools on the local computer, or click **Environment** and set **Tools Directory** to the folder that contains them. If **Tools Directory** is already set, correct it or clear it.
   * - ``The trace file could not be located in the profiler output.``
     - Open the file from the output folder. For a remote run, select **File** > **Open Remote...**. For a local run, select **File** > **Open**. Make sure that **ROCpd database** is on for ROCm Systems Profiler, or that **Analysis database** is on for ROCm Compute Profiler **Analyze**.
   * - ``Trace download failed``
     - Click **Open Trace** to download the file again.
   * - ``No response from the remote host for 10 seconds``
     - The connection dropped during the run. Check the network, and then launch again.
