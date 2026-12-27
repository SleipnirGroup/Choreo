# Code Generation (Java Only)

In Document Settings, enable Java code generation and choose an output folder
or enter an output root relative to the project directory. Save the project
before choosing a folder. Choreo infers the Java package from
directories following `java`, or you can enter a package explicitly. Choose
whether to generate variables, trajectory metadata, and ChoreoLib helpers.
Changes apply immediately when valid; text fields apply when you leave them.

Generated files update after the relevant project files save successfully.
Invalid variables or robot configuration leave the previous variables file
unchanged. Save failures pause generation; the workspace reports stale files
and lets you retry. Existing C++ or Python settings are preserved but reported
as unsupported. Disabling an output does not delete its previously generated
file; remove that file manually if it is no longer needed.

!!! tip

    Generated files depend on WPILib. Enabling ChoreoLib helpers also adds a
    ChoreoLib dependency.

!!! tip

    We recommend excluding `'**/ChoreoVars.java'` and `'**/ChoreoTraj.java'` from any Java formatter set up in your robot code. Choreo's generated files are readable, but will likely not match your formatter's rules.


Names that are not Java identifiers are sanitized. If two names produce the
same identifier, generation reports the collision rather than overwriting the
previous output.


## Variables

Choreo can output evaluated variables from the `.chex` document, including the
robot configuration. Namespaces become nested Java classes. Supported
quantities use WPILib units; other dimensions are emitted as SI doubles with a
warning. Polygons are lists of vertices.

### Example:
```java
import frc.robot.wherever.ChoreoVars;

Pose2d pose = ChoreoVars.myPoseVariable;
Distance radius = ChoreoVars.config.radius;
double gearing = ChoreoVars.config.gearing;
```

## Trajectory Names

Choreo can output trajectory names, split identifiers, duration, and start and
end poses as constants in `ChoreoTraj.java`. Paths without output are omitted
with a warning. Saved but stale output is included with a warning.

### Example: ChoreoLib
By creating trajectories with java static constants instead of strings, references to deleted, misspelled, or nonexistent trajectories are caught at compile-time instead of runtime.
```java
import static frc.robot.wherever.ChoreoTraj.*;

AutoRoutine routine = factory.newRoutine("Three Piece");
// Instead of routine.trajectory("Station To Reef 4"), do:
AutoTrajectory traj = StationToReef4.asAutoTraj(routine);
// The static constants for trajectory segments use the naming scheme
AutoTrajectory firstSegment = StationToReef4$1.asAutoTraj(routine);
```

### Example: Fetching Metadata
The ```ChoreoTraj``` class allows for trajectory data to be accessed without
loading an ```AutoTrajectory```, which is costly due to JSON parsing overhead.
```java
import frc.robot.wherever.ChoreoTraj;
import static frc.robot.wherever.ChoreoTraj.*;

Pose2d station = StationToReef4.initialPoseBlue();
Pose2d reef4 = StationToReef4.endPoseBlue();
double stationToReef4Time = StationToReef4.totalTimeSecs();
// Furthermore, if you decide to compute trajectory names during runtime,
// You can fetch their metadata like so:
String computedTrajName = "StationToReef5";
ChoreoTraj metadata = ALL_TRAJECTORIES.get(computedTrajName);
Pose2d reef5 = metadata.initialPoseBlue();
double stationToReef5Time = metadata.totalTimeSecs();
// This will throw an error if the segment doesn't exist.
double timeOfThirdSegment = metadata.segment(2).totalTimeSecs();
```

### Example: PathPlannerLib
PathPlannerLib can also leverage the safety from the ```ChoreoTraj``` class.
```java
import static frc.robot.wherever.ChoreoTraj.*;

PathPlannerPath traj = PathPlannerPath.fromChoreoTrajectory(StationToReef4.name());
PathPlannerPath firstSegment = PathPlannerPath.fromChoreoTrajectory(StationToReef4.name(), 1);
```
