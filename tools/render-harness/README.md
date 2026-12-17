# Test build

The CMake project that builds Biltroy Scope's test suites, beside the plugin
build. The suites, what they cover and how to run them are in
[tools/tests/README.md](../tests/README.md).

```powershell
cmake -S tools/render-harness -B tools/render-harness/build -DJUCE_DIR="C:/Program Files/JUCE"
cmake --build tools/render-harness/build --config Release --target PnsTestsScope PnsTestsScopeUi
```

It used to build a headless render harness and a standalone app of the
PlugNspectr 1.x Post editor; both went with the 1.x plugins
(kevin-jenkins/biltroy-bench-backlog#118).
