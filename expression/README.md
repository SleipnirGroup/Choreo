# Expression infrastructure

This directory contains the expression core, evaluation library, language
server, service, and `wpilib-extras`. To build and test them together:

```powershell
cmake -S .\expression -B .\expression\build
cmake --build .\expression\build --config RelWithDebInfo
ctest --test-dir .\expression\build -C RelWithDebInfo --output-on-failure
```

The unified build enables all tests by default when configured directly and
requires Python 3 for the service's stdio integration tests. The individual
packages can still be configured separately; see the [core](core/README.md),
[evaluation](evaluation/README.md), and [service](service/README.md) guides.
