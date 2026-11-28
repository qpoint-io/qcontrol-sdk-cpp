# C++ SDK examples

Each directory is one plugin, built with CMake as a shared library from `src/plugin.cpp`. The harness scripts next to these directories exercise the plugins under `qcontrol run`.

A plugin outside this tree does not have to use CMake. The shared library only has to export `qcontrol_plugin`.
