# Editing paths

Choreo generates trajectories through waypoints while respecting the robot
configuration and path constraints.

Use the Paths search to filter names, optionally with a regular expression.
The alphabetical sort button changes the displayed order without changing the
project. Drag the sidebar's right edge to resize it.

## Waypoints

Select a waypoint tool in the top toolbar, then click the field to add that
kind of waypoint. Select a waypoint to edit its Pose expression.
The fixed 2026 field uses its center as the origin: +x points toward the blue
wall and +y is left when facing +x. Pose expressions can refer to values in the
variables document. Use the geometry handles to edit supported expressions;
shared references may be locked.
Use the **Variables** icon beside the field view controls to open the variables
document on the right; the evaluated robot configuration remains available in
Document Settings. Missing
or invalid required robot configuration declarations are reported above the
variables editor. Document Settings also has Controls and Code Generation tabs.

Drag a waypoint's center or heading handle to select and move it in one
gesture. The waypoint panel selects which components are fixed: pose, translation,
heading, or neither. Unfixed components provide an initial guess for the
optimizer. Drag waypoints in the sidebar to reorder them, or focus a waypoint
row and use Space, the arrow keys, and Space to move it with the keyboard. Use
the delete icon to remove a waypoint.

The Intervals override controls the number of intervals between a waypoint and
the next; ten intervals produce eleven samples including the endpoints. With
the override off, the displayed count comes from the last generated output and
is blank until that segment has been generated. The saved manual value is
preserved when switching between modes. Split
divides the trajectory without requiring the robot to stop. Use a Stop Point
constraint to require a stop.

## Constraints

Select a constraint tool in the top toolbar and click a waypoint to place it.
Click the midpoint of a segment to place a range constraint. The available tools
are Stop Point, Point At, Heading, Max Linear Velocity, Max Linear
Acceleration, and Max Angular Velocity. Use the sidebar toggle to enable or
disable a constraint; select it to edit its waypoint scope and expressions. A Point At target is a
field-relative Translation; its heading is a robot-relative Rotation. Use the
scope slider to choose waypoint endpoints, or Start and End to follow the
current first and last waypoints.
The selected constraint's range appears on the field. Point At targets and
supported heading expressions can be edited with geometry handles; components
that depend on shared values may be locked.

## Event markers

Select the **Event Marker** tool and click a waypoint to place a marker. Select
it in the sidebar to edit its name, enabled state, waypoint anchor, and time
offset. Markers do not contain command bindings.
Their names and resolved times are available to ChoreoLib.

Marker timing uses the anchor's time from the last generated trajectory plus
the offset. Offset changes do not require regeneration. Disabled markers and
markers outside the trajectory are omitted from the field and timeline
preview. Invalid offsets retain the last valid value for preview when one is
available, with a warning.

## Generating and viewing

At least two waypoints and a valid variables document and robot configuration
are required to generate a trajectory. Use **Generate** to generate the active
path or cancel its running generation. The Paths toolbar can generate every
eligible path or only those with outdated output; its cancel button stops the
current batch. Existing output remains visible when inputs change, with its
freshness indicated.

Use the playback controls to inspect generated output. The right-side controls
fit the view to the waypoints and select a path gradient. Playback loops until
paused. **View layers** controls
the field, grid, trajectory, samples, waypoints, and a 180-degree rotated
trajectory preview for the opposite alliance. The Focus layer lets you choose
which waypoint range to display. The flipped preview does not change the saved
trajectory. Double-click a path name to rename it; expand its path settings to
edit the target time step.
