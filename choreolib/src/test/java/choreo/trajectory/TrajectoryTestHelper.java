// Copyright (c) Choreo contributors

package choreo.trajectory;

import java.util.ArrayList;
import java.util.List;
import org.wpilib.math.geometry.Pose2d;
import org.wpilib.math.kinematics.ChassisAccelerations;
import org.wpilib.math.kinematics.ChassisVelocities;
import org.wpilib.math.trajectory.HolonomicSample;

public class TrajectoryTestHelper {
  private static final double DT = 0.005;

  public static Trajectory<HolonomicSample> linearTrajectory(
      String name, Pose2d start, Pose2d end, double duration) {
    int sampleCount = (int) Math.floor(duration / DT);
    if (sampleCount < 2) {
      throw new IllegalArgumentException("Duration is too short for a trajectory");
    }

    List<HolonomicSample> samples = new ArrayList<>();
    Pose2d lastPose = start;
    double lastVx = 0.01, lastVy = 0.01, lastOmega = 0.01;
    for (int i = 0; i < sampleCount; i++) {
      Pose2d pose = start.interpolate(end, (i * DT) / duration);
      double vx = (pose.getX() - lastPose.getX()) / DT;
      double vy = (pose.getY() - lastPose.getY()) / DT;
      double omega = (pose.getRotation().getRadians() - lastPose.getRotation().getRadians()) / DT;
      samples.add(
          new HolonomicSample(
              i * DT,
              pose,
              new ChassisVelocities(vx, vy, omega),
              new ChassisAccelerations(
                  (vx - lastVx) / DT, (vy - lastVy) / DT, (omega - lastOmega) / DT)));
      lastPose = pose;
      lastVx = vx;
      lastVy = vy;
      lastOmega = omega;
    }
    return new Trajectory<>(name, HolonomicSample.class, samples, List.of(), List.of());
  }
}
