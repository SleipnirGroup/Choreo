# Getting Started

## Installing ChoreoLib

To use ChoreoLib in your robot code, it must first be installed as a vendor library. For more information about installing vendor libraries, see [WPILib's documentation](https://docs.wpilib.org/en/stable/docs/software/vscode-overview/3rd-party-libraries.html#installing-libraries) about installing in online mode.

=== "Java/C++"

    Use the following JSON URL to install ChoreoLib:

    === "Release"

        ```
        https://choreo.autos/lib/ChoreoLib2027Alpha.json
        ```

    This installs ChoreoLib for WPILib's Commands v2 (Java and C++).

=== "Java (Commands v3)"

    If your robot uses WPILib's Commands v3, install the Commands v3 build of ChoreoLib with this JSON URL instead:

    === "Release"

        ```
        https://choreo.autos/lib/ChoreoLib2027AlphaCommands3.json
        ```

    !!! warning
        The Commands v2 and Commands v3 builds of ChoreoLib can't be installed together. There is no C++ build for Commands v3, because WPILib only provides Commands v3 for Java. See [AutoFactory (Commands v3)](./auto-factory-cmd3.md) for how to use it.

=== "Python"

    PyPI package: `sleipnirgroup-choreolib`

## Setting up the Drive Subsystem

Across all of ChoreoLib's APIs, your robot's drive subsystem is expected to be set up to handle trajectory following. Due to its complexity, the task of implementing how to follow a trajectory is left up to the user. The WPILib samples contain pose, velocity, and acceleration; they do not contain wheel forces.

In general, trajectory followers accept trajectory "samples" that represent the state of a trajectory at a specific point in time. Below are some basic example implementations of trajectory followers.

!!! note
    Details for loading and running trajectories using a trajectory follower can be found later in the ChoreoLib documentation.

=== "Swerve"

    WPILib's `HolonomicSample` represents a single swerve drive sample. This example applies a given sample's velocity to the drivetrain, as well as additional feedback based on the robot's distance from the sample to "push" the robot back to the trajectory, if it is off-course.

    === "Java"

        ```java title="Drive.java"
        public class Drive extends SubsystemBase {
            private final PIDController xController = new PIDController(10.0, 0.0, 0.0);
            private final PIDController yController = new PIDController(10.0, 0.0, 0.0);
            private final PIDController headingController = new PIDController(7.5, 0.0, 0.0);

            public Drive() {
                // Other subsystem initialization code
                // ...

                headingController.enableContinuousInput(-Math.PI, Math.PI);
            }

            public void followTrajectory(HolonomicSample sample) {
                // Get the current pose of the robot
                Pose2d pose = getPose();

                // Generate the next speeds for the robot
                ChassisVelocities speeds = new ChassisVelocities(
                    sample.velocity.vx + xController.calculate(pose.getX(), sample.pose.getX()),
                    sample.velocity.vy + yController.calculate(pose.getY(), sample.pose.getY()),
                    sample.velocity.omega + headingController.calculate(pose.getRotation().getRadians(), sample.pose.getRotation().getRadians())
                );

                // Apply the generated speeds
                driveFieldRelative(speeds);
            }
        }
        ```

    === "C++"

        === "Source"

            ```cpp title="Drive.cpp"
            Drive::Drive() {
                headingController.EnableContinuousInput(-M_PI, M_PI);
            };

            void Drive::FollowTrajectory(const wpi::math::HolonomicSample& sample) {
                // Get the current pose of the robot
                wpi::math::Pose2d pose = GetPose();

                // Calculate feedback velocities
                wpi::units::meters_per_second_t xFeedback{xController.Calculate(pose.X().value(), sample.pose.X().value())};
                wpi::units::meters_per_second_t yFeedback{yController.Calculate(pose.Y().value(), sample.pose.Y().value())};
                wpi::units::radians_per_second_t headingFeedback{
                    headingController.Calculate(pose.Rotation().Radians().value(), sample.pose.Rotation().Radians().value())
                };

                // Generate the next speeds for the robot
                wpi::math::ChassisVelocities speeds{
                    sample.velocity.vx + xFeedback,
                    sample.velocity.vy + yFeedback,
                    sample.velocity.omega + headingFeedback
                };

                // Apply the generated speeds
                DriveFieldRelative(speeds);
            };
            ```

        === "Header"

            ```cpp title="Drive.h"
            class Drive : public wpi::cmd::SubsystemBase {
                public:
                    void FollowTrajectory(const wpi::math::HolonomicSample& sample);

                private:
                    wpi::math::PIDController xController{10.0, 0.0, 0.0};
                    wpi::math::PIDController yController{10.0, 0.0, 0.0};
                    wpi::math::PIDController headingController{7.5, 0.0, 0.0};
            };
            ```

    === "Python"

        ```python title="drive.py"
        class Drive(Subsystem):
            def __init__(self):
                super().__init__()

                # Other subsystem initialization code
                # ...

                self.x_controller = PIDController(10.0, 0.0, 0.0)
                self.y_controller = PIDController(10.0, 0.0, 0.0)
                self.heading_controller = PIDController(7.5, 0.0, 0.0)

                self.heading_controller.enableContinuousInput(-math.pi, math.pi)

            def follow_trajectory(self, sample):
                # Get the current pose of the robot
                pose = self.get_pose()

                # Generate the next speeds for the robot
                speeds = ChassisVelocities(
                    sample.velocity.vx + self.x_controller.calculate(pose.x, sample.pose.x),
                    sample.velocity.vy + self.y_controller.calculate(pose.y, sample.pose.y),
                    sample.velocity.omega + self.heading_controller.calculate(pose.rotation().radians(), sample.pose.rotation().radians())
                )

                # Apply the generated speeds
                self.drive_field_relative(speeds)
        ```

=== "Differential (Tank)"

    WPILib's `DifferentialSample` represents a single differential drive sample. This example applies a given sample's velocity to the drivetrain, as well as additional feedback based on the robot's distance from the sample to "push" the robot back to the trajectory, if it is off-course.

    === "Java"

        ```java title="Drive.java"
        public class Drive extends SubsystemBase {
            private final LTVUnicycleController controller = new LTVUnicycleController(0.02);

            public void followTrajectory(DifferentialSample sample) {
                // Get the current pose of the robot
                Pose2d pose = getPose();

                // Generate the next speeds for the robot
                ChassisVelocities speeds = controller.calculate(pose, sample);

                // Apply the generated speeds
                drive(speeds);

                // Or, if you don't drive via ChassisSpeeds
                DifferentialDriveWheelVelocities wheelSpeeds = kinematics.toWheelVelocities(speeds); // (1)
                drive(wheelSpeeds.left, wheelSpeeds.right);
            }
        }
        ```

        1. For more information about differential drive kinematics, see [WPILib's documentation](https://docs.wpilib.org/en/stable/docs/software/kinematics-and-odometry/differential-drive-kinematics.html). In this example, we assume you have created an instance of `DifferentialDriveKinematics`, named `kinematics`.

    === "C++"

        === "Source"

            ```cpp title="Drive.cpp"
            void Drive::FollowTrajectory(const wpi::math::DifferentialSample& sample) {
                // Get the current pose of the robot
                wpi::math::Pose2d pose = GetPose();

                // Generate the next speeds for the robot
                wpi::math::ChassisVelocities speeds = controller.Calculate(pose, sample);

                // Apply the generated speeds
                Drive(speeds);

                // Or, if you don't drive via ChassisSpeeds
                wpi::math::DifferentialDriveWheelVelocities wheelSpeeds = kinematics.ToWheelVelocities(speeds); // (1)
                Drive(wheelSpeeds.left, wheelSpeeds.right);
            };
            ```

            1. For more information about differential drive kinematics, see [WPILib's documentation](https://docs.wpilib.org/en/stable/docs/software/kinematics-and-odometry/differential-drive-kinematics.html). In this example, we assume you have created an instance of `DifferentialDriveKinematics`, named `kinematics`.

        === "Header"

            ```cpp title="Drive.h"
            class Drive : public wpi::cmd::SubsystemBase {
                public:
                    void FollowTrajectory(const wpi::math::DifferentialSample& sample);

                private:
                    wpi::math::LTVUnicycleController controller{0.02_s};
            };
            ```

    === "Python"

        ```python title="drive.py"
        class Drive(Subsystem):
            def __init__(self):
                super().__init__()

                # Other subsystem initialization code
                # ...

                self.controller = LTVUnicycleController(0.02)

            def follow_trajectory(self, sample):
                # Get the current pose of the robot
                pose = self.get_pose()

                # Generate the next speeds for the robot
                speeds = self.controller.calculate(pose, sample)

                # Apply the generated speeds
                self.drive(speeds)

                # Or, if you don't drive via ChassisSpeeds
                wheelSpeeds = self.kinematics.to_wheel_velocities(speeds) # (1)
                self.drive(wheelSpeeds.left, wheelSpeeds.right)
        ```

        1. For more information about differential drive kinematics, see [WPILib's documentation](https://docs.wpilib.org/en/stable/docs/software/kinematics-and-odometry/differential-drive-kinematics.html). In this example, we assume you have created an instance of `DifferentialDriveKinematics`, named `kinematics`.

## Choreo-Specific Alerts
Choreo primarily uses the WPILib Alerts API to provide users with internal warnings, errors or information. These alerts can be found under the SmartDashboard/ChoreoAlert section within networktables.

To visualize these alerts in a dashboard such as AdvantageScope simply drag the ChoreoAlert group outwards onto the "discrete fields" section in advantagescope or the main dashboard panel.

## Next Steps

<div class="grid cards" markdown>

-   __[:octicons-arrow-right-24: Auto Factory (Java Only)](auto-factory-cmd2.md)__

    ---

    Load and follow trajectories utilizing triggers and command compositions to create advanced autonomous routines

-   __[:octicons-arrow-right-24: Trajectory API](./trajectory-api.md)__

    ---

    Load and follow trajectories generated by Choreo

</div>
