# Transitional generator worker

The worker consumes evaluated v4 project and trajectory snapshots and writes a
separate output trajectory. It does not own project files or evaluate
expressions. Swerve and differential drives are supported; mecanum is rejected.
Automatic interval counts use a motion-time estimate and wheel-spacing limit;
manual counts remain unchanged in the input snapshot. The output has one more
sample than the sum of its segment intervals: adjacent segments share their
waypoint sample, and the final waypoint contributes the last sample.
Initial headings are adjusted for applicable heading, Point At, and
zero-angular-velocity constraints without changing the saved waypoint poses.
The reviewed solver uses motor free speed and stall torque directly. Motor
constants and current limits are stored in the v4 configuration but are not
modeled by this transitional worker.

```powershell
cmake -S generator -B build\generator
cmake --build build\generator --config Release
ctest --test-dir build\generator -C Release --output-on-failure
```

Invoke it with `--chor`, `--trajectory`, and `--output` paths. The optional
`--progress-url` sends progress to a WebSocket listener. The transitional
desktop invokes the worker with temporary input and output files, validates
candidate results and progress, and supports cancellation.
For local development, set `CHOREO_GENERATOR` to the built executable. Release
builds bundle the worker and its runtime libraries in the native resources.
