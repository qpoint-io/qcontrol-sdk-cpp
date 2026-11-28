# Shared library the host loads as netstat-observe.
# This target compiles src/plugin.cpp only. It does not compile the C fixture.
qcontrol_cpp_plugin(netstat-observe)
