// Copyright (c) Choreo contributors

package choreo.trajectory;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertInstanceOf;

import choreo.util.ChoreoAllianceFlipUtil.Flipper;
import org.junit.jupiter.api.Test;
import org.wpilib.math.geometry.Pose2d;
import org.wpilib.math.geometry.Rotation2d;
import org.wpilib.math.kinematics.ChassisAccelerations;
import org.wpilib.math.kinematics.ChassisVelocities;
import org.wpilib.math.trajectory.DifferentialSample;
import org.wpilib.math.trajectory.HolonomicSample;

public class SampleFlippingTest {
  private static final double FIELD_LENGTH_2026 = 16.541;
  private static final double FIELD_WIDTH_2026 = 8.0692;

  @Test
  void transformsCenteredFieldCornersAndHeadings() {
    var corner =
        new Pose2d(FIELD_LENGTH_2026 / 2, FIELD_WIDTH_2026 / 2, Rotation2d.fromRadians(0.7));
    Flipper xFlipper = Flipper.mirroredX(FIELD_LENGTH_2026, FIELD_WIDTH_2026);
    Flipper yFlipper = Flipper.mirroredY(FIELD_LENGTH_2026, FIELD_WIDTH_2026);
    Flipper rotateFlipper = Flipper.rotatedAround(FIELD_LENGTH_2026, FIELD_WIDTH_2026);
    var xMirror = xFlipper.flip(corner);
    var yMirror = yFlipper.flip(corner);
    var rotated = rotateFlipper.flip(corner);
    assertEquals(-FIELD_LENGTH_2026 / 2, xMirror.getX(), 1e-9);
    assertEquals(FIELD_WIDTH_2026 / 2, xMirror.getY(), 1e-9);
    assertEquals(Math.PI - 0.7, xMirror.getRotation().getRadians(), 1e-9);
    assertEquals(FIELD_LENGTH_2026 / 2, yMirror.getX(), 1e-9);
    assertEquals(-FIELD_WIDTH_2026 / 2, yMirror.getY(), 1e-9);
    assertEquals(-0.7, yMirror.getRotation().getRadians(), 1e-9);
    assertEquals(-FIELD_LENGTH_2026 / 2, rotated.getX(), 1e-9);
    assertEquals(-FIELD_WIDTH_2026 / 2, rotated.getY(), 1e-9);
    assertEquals(
        Rotation2d.fromRadians(Math.PI + 0.7).getRadians(),
        rotated.getRotation().getRadians(),
        1e-9);
    var center = rotateFlipper.flip(new Pose2d());
    assertEquals(0.0, center.getX(), 1e-9);
    assertEquals(0.0, center.getY(), 1e-9);
  }

  @Test
  void transformsWpilibSamplesAndPreservesDifferentialType() {
    var sample =
        new DifferentialSample(
            2,
            new Pose2d(1, 2, Rotation2d.fromRadians(0.7)),
            new ChassisVelocities(3, 4, 5),
            new ChassisAccelerations(6, 7, 8),
            9,
            10);
    Flipper[] flippers = {
      Flipper.mirroredX(FIELD_LENGTH_2026, FIELD_WIDTH_2026),
      Flipper.mirroredY(FIELD_LENGTH_2026, FIELD_WIDTH_2026),
      Flipper.rotatedAround(FIELD_LENGTH_2026, FIELD_WIDTH_2026)
    };
    double[] xSigns = {-1, 1, -1};
    double[] ySigns = {1, -1, -1};
    for (int i = 0; i < flippers.length; i++) {
      HolonomicSample asHolonomic = sample;
      var transformed = assertInstanceOf(DifferentialSample.class, flippers[i].flip(asHolonomic));
      double xSign = xSigns[i];
      double ySign = ySigns[i];
      assertEquals(2, transformed.time, 1e-9);
      assertEquals(flippers[i].flip(sample.pose), transformed.pose);
      assertEquals(xSign * 3, transformed.velocity.vx, 1e-9);
      assertEquals(ySign * 4, transformed.velocity.vy, 1e-9);
      assertEquals(xSign * ySign * 5, transformed.velocity.omega, 1e-9);
      assertEquals(xSign * 6, transformed.acceleration.ax, 1e-9);
      assertEquals(ySign * 7, transformed.acceleration.ay, 1e-9);
      assertEquals(xSign * ySign * 8, transformed.acceleration.alpha, 1e-9);
      assertEquals(i < 2 ? 10 : 9, transformed.leftVelocity, 1e-9);
      assertEquals(i < 2 ? 9 : 10, transformed.rightVelocity, 1e-9);
      assertEquals(sample, flippers[i].flip(transformed));
    }
    HolonomicSample holonomic =
        new HolonomicSample(sample.time, sample.pose, sample.velocity, sample.acceleration);
    var transformed = flippers[0].flip(holonomic);
    assertEquals(HolonomicSample.class, transformed.getClass());
    assertEquals(-3, transformed.velocity.vx, 1e-9);
    assertEquals(4, transformed.velocity.vy, 1e-9);
    assertEquals(-5, transformed.velocity.omega, 1e-9);
    assertEquals(flippers[2].flip(holonomic), flippers[1].flip(flippers[0].flip(holonomic)));
  }
}
