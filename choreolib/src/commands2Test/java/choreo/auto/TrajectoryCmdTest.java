// Copyright (c) Choreo contributors

package choreo.auto;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertTrue;

import choreo.trajectory.Trajectory;
import choreo.trajectory.TrajectoryTestHelper;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.atomic.AtomicReference;
import org.junit.jupiter.api.Test;
import org.wpilib.command2.Command;
import org.wpilib.command2.CommandScheduler;
import org.wpilib.command2.SchedulerMaker;
import org.wpilib.command2.Subsystem;
import org.wpilib.hardware.hal.HAL;
import org.wpilib.hardware.hal.RobotMode;
import org.wpilib.math.geometry.Pose2d;
import org.wpilib.math.geometry.Rotation2d;
import org.wpilib.math.kinematics.ChassisAccelerations;
import org.wpilib.math.kinematics.ChassisVelocities;
import org.wpilib.math.trajectory.DifferentialSample;
import org.wpilib.math.trajectory.HolonomicSample;
import org.wpilib.simulation.DriverStationSim;
import org.wpilib.simulation.SimHooks;

public class TrajectoryCmdTest {
  private static final Pose2d start = new Pose2d();
  private static final Pose2d end = new Pose2d(2.0, 2.0, Rotation2d.k180deg);

  @Test
  public void testExecution() {
    assert HAL.initialize();
    CommandScheduler scheduler = SchedulerMaker.make();
    AtomicReference<Pose2d> pose = new AtomicReference<>(new Pose2d());
    AutoFactory factory = AutoTestHelper.factory(false, pose);
    Trajectory<HolonomicSample> trajectory =
        TrajectoryTestHelper.linearTrajectory("test", start, end, 3.0);

    Command trajectoryCmd = factory.trajectoryCmd(trajectory);

    scheduler.schedule(trajectoryCmd);

    // trajectoryCmd should be scheduled for trajectory.getTotalTime() seconds and call the sample
    // consumer on every cycle of that duration

    SimHooks.pauseTiming();

    updateAndAssertIsAutonomous();

    for (int i = 0; i < 149; i++) {
      scheduler.run();
      assertTrue(scheduler.isScheduled(trajectoryCmd));
      SimHooks.stepTiming(0.02);
    }

    SimHooks.stepTiming(0.1);
    scheduler.run();

    assertFalse(scheduler.isScheduled(trajectoryCmd));

    assertTrue(pose.get().getTranslation().getDistance(end.getTranslation()) < 0.5);

    updateAndAssertIsAutonomous();

    SimHooks.resumeTiming();
  }

  @Test
  void runsDifferentialControllerAndLogger() {
    assertTrue(HAL.initialize());
    var samples =
        List.of(
            new DifferentialSample(
                0, start, new ChassisVelocities(), new ChassisAccelerations(), 0, 0),
            new DifferentialSample(
                1, end, new ChassisVelocities(), new ChassisAccelerations(), 0, 0));
    var trajectory =
        new Trajectory<>("differential", DifferentialSample.class, samples, List.of(), List.of());
    var received = new AtomicReference<DifferentialSample>();
    var logged = new ArrayList<Boolean>();
    var factory =
        new AutoFactory(
            () -> start,
            pose -> {},
            received::set,
            false,
            new Subsystem() {},
            (path, starting) -> logged.add(starting));
    var command = factory.trajectoryCmd(trajectory);
    command.initialize();
    command.execute();
    assertTrue(received.get() instanceof DifferentialSample);
    command.end(false);
    assertEquals(List.of(true, false), logged);
    assertEquals(samples.getLast(), received.get());
  }

  private void updateAndAssertIsAutonomous() {
    DriverStationSim.setDsAttached(true);
    DriverStationSim.setEnabled(true);
    DriverStationSim.setRobotMode(RobotMode.AUTONOMOUS);
    DriverStationSim.notifyNewData();
    assertTrue(DriverStationSim.getRobotMode() == RobotMode.AUTONOMOUS);
  }
}
