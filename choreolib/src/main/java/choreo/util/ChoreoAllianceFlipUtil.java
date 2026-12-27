// Copyright (c) Choreo contributors

package choreo.util;

import static choreo.util.FieldDimensions.FIELD_LENGTH;
import static choreo.util.FieldDimensions.FIELD_WIDTH;

import java.util.Optional;
import java.util.function.Supplier;
import org.wpilib.driverstation.Alliance;
import org.wpilib.driverstation.MatchState;
import org.wpilib.math.geometry.Pose2d;
import org.wpilib.math.geometry.Pose3d;
import org.wpilib.math.geometry.Rotation2d;
import org.wpilib.math.geometry.Rotation3d;
import org.wpilib.math.geometry.Translation2d;
import org.wpilib.math.geometry.Translation3d;
import org.wpilib.math.kinematics.ChassisAccelerations;
import org.wpilib.math.kinematics.ChassisVelocities;
import org.wpilib.math.trajectory.DifferentialSample;
import org.wpilib.math.trajectory.HolonomicSample;

/**
 * A utility to standardize flipping of coordinate data based on the current alliance across
 * different years.
 *
 * <p>If every vendor used this, the user would be able to specify the year and no matter the year
 * the vendor's code is from, the user would be able to flip as expected.
 *
 * <p>This API still allows vendors and users to match case against the flipping variant as a way to
 * specially handle cases or throw errors if a variant is explicitly not supported.
 */
public class ChoreoAllianceFlipUtil {
  /** The flipper to use for flipping coordinates. */
  public abstract static class Flipper {
    /** Constructs a flipper. */
    protected Flipper() {}

    /** X becomes -x, leaves the y coordinate unchanged, and heading becomes PI - heading. */
    static class MirroredX extends Flipper {
      public MirroredX(double fieldLength, double fieldWidth) {
        super(fieldLength, fieldWidth);
      }

      public double flipX(double x) {
        return -x;
      }

      public double flipY(double y) {
        return y;
      }

      public double flipHeading(double heading) {
        return Math.PI - heading;
      }

      public Rotation2d flip(Rotation2d rotation) {
        return new Rotation2d(-rotation.getCos(), rotation.getSin());
      }
    }

    /**
     * Creates a new flipper that mirrors across x=0. This is intended for alliance-based flipping
     * in rotationally asymmetric games.
     *
     * @param fieldLength The length of the field.
     * @param fieldWidth The width of the field.
     * @return a new flipper.
     */
    public static MirroredX mirroredX(double fieldLength, double fieldWidth) {
      return new MirroredX(fieldLength, fieldWidth);
    }

    /**
     * More used for left-right variants on the same alliance. X is unchanged, Y becomes -y, and
     * heading becomes -heading.
     */
    static class MirroredY extends Flipper {
      public MirroredY(double fieldLength, double fieldWidth) {
        super(fieldLength, fieldWidth);
      }

      public double flipX(double x) {
        return x;
      }

      public double flipY(double y) {
        return -y;
      }

      public double flipHeading(double heading) {
        return -heading;
      }

      public Rotation2d flip(Rotation2d rotation) {
        return new Rotation2d(rotation.getCos(), -rotation.getSin());
      }
    }

    /**
     * Creates a new flipper that mirrors across y=0. This keeps the positions on the same alliance
     * half, but can be used to mirror left and right sides of the field, from driver perspective.
     *
     * @param fieldLength The length of the field.
     * @param fieldWidth The width of the field.
     * @return a new flipper.
     */
    public static MirroredY mirroredY(double fieldLength, double fieldWidth) {
      return new MirroredY(fieldLength, fieldWidth);
    }

    /** X becomes -x, Y becomes -y, and heading becomes PI + heading. */
    static class RotatedAround extends Flipper {
      public RotatedAround(double fieldLength, double fieldWidth) {
        super(fieldLength, fieldWidth);
        this.mirrorX = mirroredX(fieldLength, fieldWidth);
        this.mirrorY = mirroredY(fieldLength, fieldWidth);
      }

      MirroredX mirrorX = mirroredX(getFieldLength(), getFieldWidth());
      MirroredY mirrorY = mirroredY(getFieldLength(), getFieldWidth());

      public double flipX(double x) {
        return mirrorX.flipX(mirrorY.flipX(x));
      }

      public double flipY(double y) {
        return mirrorX.flipY(mirrorY.flipY(y));
      }

      public double flipHeading(double heading) {
        return mirrorX.flipHeading(mirrorY.flipHeading(heading));
      }

      public Rotation2d flip(Rotation2d rotation) {
        return new Rotation2d(-rotation.getCos(), -rotation.getSin());
      }
    }
    ;

    /**
     * Creates a new rotated flipper around the center of the field. This is intended for
     * alliance-based flipping in rotationally symmetric games.
     *
     * @param fieldLength The length of the field.
     * @param fieldWidth The width of the field.
     * @return A new rotated flipper around the center of the field.
     */
    public static RotatedAround rotatedAround(double fieldLength, double fieldWidth) {
      return new RotatedAround(fieldLength, fieldWidth);
    }

    // ***** Class Definition *****/

    double fieldLength;
    double fieldWidth;

    /**
     * Constructs a flipper with the given field dimensions.
     *
     * @param fieldLength The length of the field.
     * @param fieldWidth The width of the field.
     */
    public Flipper(double fieldLength, double fieldWidth) {
      this.fieldLength = fieldLength;
      this.fieldWidth = fieldWidth;
    }

    /**
     * Gets the length (X axis) of the field.
     *
     * @return the length (X axis) of the field.
     */
    public double getFieldLength() {
      return fieldLength;
    }

    /**
     * Gets the width (Y axis) of the field.
     *
     * @return the width (Y axis) of the field.
     */
    public double getFieldWidth() {
      return fieldWidth;
    }

    /**
     * Flips the X coordinate.
     *
     * @param x The X coordinate to flip.
     * @return The flipped X coordinate.
     */
    public abstract double flipX(double x);

    /**
     * Flips the Y coordinate.
     *
     * @param y The Y coordinate to flip.
     * @return The flipped Y coordinate.
     */
    public abstract double flipY(double y);

    /**
     * Flips the heading.
     *
     * @param heading The heading to flip.
     * @return The flipped heading.
     */
    public abstract double flipHeading(double heading);

    /**
     * Flips a Rotation2d.
     *
     * @param rotation the Rotation2d to flip.
     * @return The flipped Rotation2d.
     */
    public abstract Rotation2d flip(Rotation2d rotation);

    /**
     * Flips a WPILib trajectory sample, including its field-relative velocity and acceleration.
     * Differential samples retain their type and wheel velocities.
     *
     * @param sample The sample to flip.
     * @return The flipped sample.
     */
    public HolonomicSample flip(HolonomicSample sample) {
      if (sample instanceof DifferentialSample differential) {
        return flip(differential);
      }
      return flipHolonomic(sample);
    }

    /**
     * Flips a WPILib differential sample.
     *
     * @param sample The sample to flip.
     * @return The flipped sample.
     */
    public DifferentialSample flip(DifferentialSample sample) {
      boolean reflected = (flipX(1) - flipX(0)) * (flipY(1) - flipY(0)) < 0;
      return new DifferentialSample(
          flipHolonomic(sample),
          reflected ? sample.rightVelocity : sample.leftVelocity,
          reflected ? sample.leftVelocity : sample.rightVelocity);
    }

    private HolonomicSample flipHolonomic(HolonomicSample sample) {
      double xSign = flipX(1) - flipX(0);
      double ySign = flipY(1) - flipY(0);
      double angularSign = xSign * ySign;
      return new HolonomicSample(
          sample.time,
          flip(sample.pose),
          new ChassisVelocities(
              xSign * sample.velocity.vx,
              ySign * sample.velocity.vy,
              angularSign * sample.velocity.omega),
          new ChassisAccelerations(
              xSign * sample.acceleration.ax,
              ySign * sample.acceleration.ay,
              angularSign * sample.acceleration.alpha));
    }

    /**
     * Flips a Translation2d.
     *
     * @param translation the Translation2d to flip.
     * @return The flipped Translation2d.
     */
    public Translation2d flip(Translation2d translation) {
      return new Translation2d(flipX(translation.getX()), flipY(translation.getY()));
    }

    /**
     * Flips the pose.
     *
     * @param pose The pose to flip.
     * @return The flipped pose.
     */
    public Pose2d flip(Pose2d pose) {
      return new Pose2d(flip(pose.getTranslation()), flip(pose.getRotation()));
    }

    /**
     * Flips the translation.
     *
     * @param translation The translation to flip.
     * @return The flipped translation.
     */
    public Translation3d flip(Translation3d translation) {
      return new Translation3d(
          flipX(translation.getX()), flipY(translation.getY()), translation.getZ());
    }

    /**
     * Flips the rotation.
     *
     * @param rotation The rotation to flip.
     * @return The flipped rotation.
     */
    public Rotation3d flip(Rotation3d rotation) {
      return new Rotation3d(
          rotation.getX(), rotation.getY(), flip(rotation.toRotation2d()).getRadians());
    }

    /**
     * Flips the pose.
     *
     * @param pose The pose to flip.
     * @return The flipped pose.
     */
    public Pose3d flip(Pose3d pose) {
      return new Pose3d(flip(pose.getTranslation()), flip(pose.getRotation()));
    }

    /** The default flipper for the current FRC year. */
    public static Flipper FRC_CURRENT = rotatedAround(FIELD_LENGTH, FIELD_WIDTH);
  }

  private static Flipper activeAllianceFlip;
  private static Flipper activeMirrorX;
  private static Flipper activeMirrorY;
  private static Flipper activeRotateAround;

  static {
    setFlipper(Flipper.FRC_CURRENT);
  }

  /** Default constructor. */
  private ChoreoAllianceFlipUtil() {}

  /**
   * Get the flipper that is currently active for alliance-based flipping. It's recommended not to
   * store this locally as the flipper may change.
   *
   * @return The active flipper.
   */
  public static Flipper getFlipper() {
    return activeAllianceFlip;
  }

  /**
   * Get the flipper that is currently active for mirroring to the other alliance. It's recommended
   * not to store this locally as the flipper may change.
   *
   * @return The active alliance-mirroring flipper.
   */
  public static Flipper getMirrorX() {
    return activeMirrorX;
  }

  /**
   * Get the flipper that is currently active for mirroring left-to-right from the driver's
   * perspective. It's recommended not to store this locally as the flipper may change.
   *
   * @return The active left-right mirror flipper.
   */
  public static Flipper getMirrorY() {
    return activeMirrorY;
  }

  /**
   * Get the flipper that is currently active for rotating around the field center. It's recommended
   * not to store this locally as the flipper may change.
   *
   * @return The active rotate-around flipper.
   */
  public static Flipper getRotateAround() {
    return activeRotateAround;
  }

  /**
   * Returns if you are on red alliance.
   *
   * @return If you are on red alliance.
   */
  public static boolean shouldFlip() {
    return MatchState.getAlliance().orElse(Alliance.BLUE) == Alliance.RED;
  }

  /**
   * Sets the flipper to use for alliance-based flipping. This will also set the mirror flippers
   * based on the new flipper. You should only need to do this if you want to change the flipping
   * behavior from the default, which is set based on the field dimensions and symmetry for the
   * current FRC year. It's recommended to call this in a static block in Robot or equivalent so
   * that it's set before any flipping is done.
   *
   * @param flipper The new flipper to use for alliance-based flipping.
   */
  public static void setFlipper(Flipper flipper) {
    activeAllianceFlip = flipper;
    activeMirrorX = Flipper.mirroredX(flipper.getFieldLength(), flipper.getFieldWidth());
    activeMirrorY = Flipper.mirroredY(flipper.getFieldLength(), flipper.getFieldWidth());
    activeRotateAround = Flipper.rotatedAround(flipper.getFieldLength(), flipper.getFieldWidth());
  }

  /**
   * Flips the X coordinate to the other alliance.
   *
   * @param x The X coordinate to flip.
   * @return The flipped X coordinate.
   */
  public static double flipX(double x) {
    return activeAllianceFlip.flipX(x);
  }

  /**
   * Flips the Y coordinate to the other alliance.
   *
   * @param y The Y coordinate to flip.
   * @return The flipped Y coordinate.
   */
  public static double flipY(double y) {
    return activeAllianceFlip.flipY(y);
  }

  /**
   * Flips the heading to the other alliance.
   *
   * @param heading The heading to flip.
   * @return The flipped heading.
   */
  public static double flipHeading(double heading) {
    return activeAllianceFlip.flipHeading(heading);
  }

  /**
   * Flips the translation to the other alliance.
   *
   * @param translation The translation to flip.
   * @return The flipped translation.
   */
  public static Translation2d flip(Translation2d translation) {
    return activeAllianceFlip.flip(translation);
  }

  /**
   * Flips the rotation to the other alliance.
   *
   * @param rotation The rotation to flip.
   * @return The flipped rotation.
   */
  public static Rotation2d flip(Rotation2d rotation) {
    return activeAllianceFlip.flip(rotation);
  }

  /**
   * Flips the pose to the other alliance.
   *
   * @param pose The pose to flip.
   * @return The flipped pose.
   */
  public static Pose2d flip(Pose2d pose) {
    return activeAllianceFlip.flip(pose);
  }

  /**
   * Flips the translation to the other alliance.
   *
   * @param translation The translation to flip.
   * @return The flipped translation.
   */
  public static Translation3d flip(Translation3d translation) {
    return activeAllianceFlip.flip(translation);
  }

  /**
   * Flips the rotation to the other alliance.
   *
   * @param rotation The rotation to flip.
   * @return The flipped rotation.
   */
  public static Rotation3d flip(Rotation3d rotation) {
    return activeAllianceFlip.flip(rotation);
  }

  /**
   * Flips the pose to the other alliance.
   *
   * @param pose The pose to flip.
   * @return The flipped pose.
   */
  public static Pose3d flip(Pose3d pose) {
    return activeAllianceFlip.flip(pose);
  }

  /**
   * Flips a WPILib trajectory sample to the other alliance.
   *
   * @param sample The sample to flip.
   * @return The flipped sample.
   */
  public static HolonomicSample flip(HolonomicSample sample) {
    return activeAllianceFlip.flip(sample);
  }

  /**
   * Flips a WPILib differential sample to the other alliance.
   *
   * @param sample The sample to flip.
   * @return The flipped sample.
   */
  public static DifferentialSample flip(DifferentialSample sample) {
    return activeAllianceFlip.flip(sample);
  }

  /**
   * Creates a Supplier&lt;Optional&lt;Pose2d&gt;&gt; based on a
   * Supplier&lt;Optional&lt;Alliance&gt;&gt; and original Optional&lt;Pose2d&gt;
   *
   * @param poseOpt The pose to flip
   * @param allianceOpt The current alliance
   * @param doFlip Returns true if flipping based on the alliance should be done
   * @return empty if the alliance is empty; the original pose optional if the alliance is blue or
   *     doFlip is false; the flipped pose optional if the alliance is red and doFlip is true
   */
  public static Supplier<Optional<Pose2d>> optionalFlippedPose2d(
      Optional<Pose2d> poseOpt, Supplier<Optional<Alliance>> allianceOpt, boolean doFlip) {
    if (poseOpt.isEmpty()) {
      return () -> Optional.empty();
    }
    Optional<Pose2d> flippedPose = poseOpt.map(ChoreoAllianceFlipUtil::flip);

    return () ->
        doFlip
            ? allianceOpt.get().flatMap(ally -> ally == Alliance.RED ? flippedPose : poseOpt)
            : poseOpt;
  }

  /**
   * Creates a Supplier&lt;Optional&lt;Translation2d&gt;&gt; that is flipped based on a
   * Supplier&lt;Optional&lt;Alliance&gt;&gt; and original Optional&lt;Translation2d&gt;
   *
   * @param translationOpt The translation to flip
   * @param allianceOpt The current alliance
   * @param doFlip Returns true if flipping based on the alliance should be done
   * @return empty if the alliance is empty; the original translation optional if the alliance is
   *     blue or doFlip is false; the flipped translation optional if the alliance is red and doFlip
   *     is true
   */
  public static Supplier<Optional<Translation2d>> optionalFlippedTranslation2d(
      Optional<Translation2d> translationOpt,
      Supplier<Optional<Alliance>> allianceOpt,
      boolean doFlip) {
    if (translationOpt.isEmpty()) {
      return () -> Optional.empty();
    }
    Optional<Translation2d> flippedTranslation = translationOpt.map(ChoreoAllianceFlipUtil::flip);

    return () ->
        doFlip
            ? allianceOpt
                .get()
                .flatMap(ally -> ally == Alliance.RED ? flippedTranslation : translationOpt)
            : translationOpt;
  }
}
