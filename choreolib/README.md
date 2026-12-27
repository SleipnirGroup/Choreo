# ChoreoLib

This is the robot-side library for loading and following Choreo paths. See the [Docs](https://choreo.autos/choreolib/installation/) for more details.

ChoreoLib targets WPILib `2027.1-1.0-beta`.

The Java, C++ and Python loaders read generated v4 trajectories and expose WPILib
holonomic and differential samples. These samples do not expose wheel forces.

Alliance transforms use field-centered coordinates: the origin is the field
center, +x points toward blue, and +y is left when facing +x. Rotational
alliance flipping negates x and y and adds pi to the heading.
