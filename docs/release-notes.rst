.. meta::
   :description: ROCm Optiq release notes
   :keywords: ROCm Optiq, release notes, ROCm

***********************************************
ROCm Optiq 1.3.0 release notes
***********************************************

These release notes describe notable changes since the previous ROCm Optiq release.

Release highlights
==================

This release adds the ability to launch a profiler from ROCm Optiq, on this computer or on a remote host over SSH, as a Tech Preview feature.

Added
=====

Tech Preview
------------

Launching a profiler and opening remote traces are in **Tech Preview**, and their functionality might change.

* **Launch a profiler**: Run ROCm Systems Profiler, ROCm Compute Profiler, or ROCprofiler-SDK from **File** > **Launch Profiler...**, on this computer or on a remote host over SSH, and open the resulting trace. See :ref:`launch-profiler`.
* **Open remote traces**: Select **File** > **Open Remote...** to browse a remote host over SSH, download a trace to the **Remote trace location**, and open it. You can cancel a download. See :ref:`open-remote-trace`.
