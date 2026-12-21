.. meta::
  :description: ROCm Optiq is a unified visualization and analysis tool for ROCm Systems Profiler, ROCprofiler-SDK, and ROCm Compute Profiler performance data on AMD GPUs.
  :keywords: ROCm Optiq, ROCm, profiler, visualization, trace, analysis, GPU, AMD, performance, Systems Profiler, ROCprofiler-SDK, Compute Profiler

************************
ROCm Optiq documentation
************************

:doc:`ROCm Optiq <what-is-optiq>` is a unified visualization and analysis tool for performance data collected by ROCm profiling tools, specifically `ROCm Systems Profiler <https://rocm.docs.amd.com/projects/rocprofiler-systems/en/latest/index.html>`_, `ROCprofiler-SDK (rocprofv3) <https://rocm.docs.amd.com/projects/rocprofiler-sdk/en/latest/>`_, and `ROCm Compute Profiler <https://rocm.docs.amd.com/projects/rocprofiler-compute/en/latest/>`_. 
It provides deep insights into both system-level behavior and kernel-level performance for applications running on the ROCm stack. 

ROCm Optiq enables developers to visualize execution traces and profiling analysis data in a single interface, helping to identify performance bottlenecks, understand hardware utilization, optimize workloads, and efficiently scale applications across CPUs and GPUs. 

The ROCm Optiq project repository is located at `https://github.com/ROCm/roc-optiq <https://github.com/ROCm/roc-optiq>`_.

.. grid:: 2
   :gutter: 3

   .. grid-item-card:: Install

      * :doc:`Install ROCm Optiq <install/optiq-install>`

   .. grid-item-card:: How to

      * :doc:`View trace data <how-to/view-trace>`
      * :doc:`View analysis data <how-to/view-analysis>`
      * :doc:`Customize ROCm Optiq <how-to/customize-views>`
      * :doc:`Ask questions and change the view with Ask Optiq <how-to/ask-optiq>`

   .. grid-item-card:: Tutorials

      * :ref:`Getting started <video-getting-started>`
      * :ref:`Tracks, events, and time ranges <video-tracks-events>`
      * :ref:`Tables, search, annotations, and settings <video-tables-search>`
      * :ref:`ROCm Compute Profiler data <video-compute-profiler>`

   .. grid-item-card:: Reference

      * :doc:`Command-line support <reference/cli-support>`
      * :doc:`Keyboard shortcuts <reference/keyboard-shortcuts>`

To contribute to the documentation, refer to the
`Programming Guide in the GitHub repo <https://github.com/ROCm/roc-optiq/blob/main/CODING.md>`_.

You can find licensing information on the
:doc:`License <license>` page.
