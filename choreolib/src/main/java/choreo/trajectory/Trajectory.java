// Copyright (c) Choreo contributors

package choreo.trajectory;

import choreo.util.ChoreoAllianceFlipUtil;
import choreo.util.ChoreoAllianceFlipUtil.Flipper;
import java.util.ArrayList;
import java.util.List;
import java.util.Optional;
import org.wpilib.math.geometry.Pose2d;
import org.wpilib.math.trajectory.DifferentialSample;
import org.wpilib.math.trajectory.DifferentialTrajectory;
import org.wpilib.math.trajectory.HolonomicSample;
import org.wpilib.math.trajectory.HolonomicTrajectory;

/**
 * A trajectory loaded from Choreo.
 *
 * @param <SampleType> WPILib DifferentialSample or HolonomicSample.
 */
public class Trajectory<SampleType extends HolonomicSample> {
  private final String name;
  private final Class<SampleType> sampleType;
  private final List<SampleType> samples;
  private final List<Integer> splits;
  private final List<EventMarker> events;
  private final org.wpilib.math.trajectory.Trajectory<? extends HolonomicSample> sampler;

  /**
   * Constructs a Trajectory with the specified parameters.
   *
   * @param name The name of the trajectory.
   * @param sampleType The WPILib sample class.
   * @param samples The samples of the trajectory.
   * @param splits The indices of the splits in the trajectory.
   * @param events The events in the trajectory.
   */
  public Trajectory(
      String name,
      Class<SampleType> sampleType,
      List<SampleType> samples,
      List<Integer> splits,
      List<EventMarker> events) {
    this.name = name;
    this.sampleType = sampleType;
    this.samples = List.copyOf(samples);
    this.splits = List.copyOf(splits);
    this.events = List.copyOf(events);
    if (sampleType != HolonomicSample.class && sampleType != DifferentialSample.class) {
      throw new IllegalArgumentException("Unsupported trajectory sample type: " + sampleType);
    }
    if (samples.stream().anyMatch(sample -> sample.getClass() != sampleType)) {
      throw new IllegalArgumentException("Trajectory samples must match the declared sample type");
    }
    if (!samples.isEmpty() && samples.get(0).time != 0) {
      throw new IllegalArgumentException("The first trajectory sample must have time zero");
    }
    for (int i = 0; i < samples.size(); i++) {
      if (!Double.isFinite(samples.get(i).time)
          || (i > 0 && samples.get(i - 1).time > samples.get(i).time)) {
        throw new IllegalArgumentException("Trajectory sample times must be finite and ordered");
      }
    }
    for (int i = 0; i < splits.size(); i++) {
      if (splits.get(i) < 0
          || splits.get(i) >= samples.size()
          || (i > 0 && splits.get(i - 1) >= splits.get(i))) {
        throw new IllegalArgumentException("Invalid trajectory split indices");
      }
    }
    if (samples.isEmpty()) {
      sampler = null;
    } else if (sampleType == DifferentialSample.class) {
      sampler =
          new DifferentialTrajectory(samples.stream().map(DifferentialSample.class::cast).toList());
    } else {
      sampler = new HolonomicTrajectory(new ArrayList<HolonomicSample>(samples));
    }
  }

  /**
   * Returns the name of the trajectory.
   *
   * @return the name of the trajectory.
   */
  public String name() {
    return name;
  }

  /**
   * Returns the samples of the trajectory.
   *
   * @return the samples of the trajectory.
   */
  public List<SampleType> samples() {
    return samples;
  }

  /**
   * Returns the indices of the splits in the trajectory.
   *
   * @return the indices of the splits in the trajectory.
   */
  public List<Integer> splits() {
    return splits;
  }

  /**
   * Returns the events in the trajectory.
   *
   * @return the events in the trajectory.
   */
  public List<EventMarker> events() {
    return events;
  }

  /**
   * Returns the first {@link SampleType} in the trajectory.
   *
   * <p>This function will return an empty Optional if the trajectory is empty.
   *
   * @param mirrorForRedAlliance whether or not to return the sample as mirrored across the field
   * @return The first {@link SampleType} in the trajectory.
   */
  public Optional<SampleType> getInitialSample(boolean mirrorForRedAlliance) {
    if (samples.isEmpty()) {
      return Optional.empty();
    }
    final var sample = samples.get(0);
    return Optional.of(
        mirrorForRedAlliance ? transform(sample, ChoreoAllianceFlipUtil.getFlipper()) : sample);
  }

  /**
   * Returns the last {@link SampleType} in the trajectory.
   *
   * <p>This function will return an empty Optional if the trajectory is empty.
   *
   * @param mirrorForRedAlliance whether or not to return the sample as mirrored across the field
   * @return The last {@link SampleType} in the trajectory.
   */
  public Optional<SampleType> getFinalSample(boolean mirrorForRedAlliance) {
    if (samples.isEmpty()) {
      return Optional.empty();
    }
    final var sample = samples.get(samples.size() - 1);
    return Optional.of(
        mirrorForRedAlliance ? transform(sample, ChoreoAllianceFlipUtil.getFlipper()) : sample);
  }

  private Optional<SampleType> sampleInternal(double timestamp) {
    if (sampler == null) {
      return Optional.empty();
    }
    return Optional.of(sampleType.cast(sampler.sampleAt(timestamp)));
  }

  /**
   * Return an interpolated sample of the trajectory at the given timestamp.
   *
   * <p>This function will return an empty Optional if the trajectory is empty.
   *
   * @param timestamp The timestamp of this sample relative to the beginning of the trajectory.
   * @param mirrorForRedAlliance whether or not to return the sample as mirrored across the field
   *     midline (as in 2023).
   * @return The SampleType at the given time.
   */
  public Optional<SampleType> sampleAt(double timestamp, boolean mirrorForRedAlliance) {
    Optional<SampleType> sample = sampleInternal(timestamp);
    return mirrorForRedAlliance
        ? sample.map(value -> transform(value, ChoreoAllianceFlipUtil.getFlipper()))
        : sample;
  }

  /**
   * Returns the initial pose of the trajectory.
   *
   * <p>This function will return an empty Optional if the trajectory is empty.
   *
   * @param mirrorForRedAlliance whether or not to return the pose as mirrored across the field
   * @return the initial pose of the trajectory.
   */
  public Optional<Pose2d> getInitialPose(boolean mirrorForRedAlliance) {
    if (samples.isEmpty()) {
      return Optional.empty();
    }
    return getInitialSample(mirrorForRedAlliance).map(sample -> sample.pose);
  }

  /**
   * Returns the final pose of the trajectory.
   *
   * <p>This function will return an empty Optional if the trajectory is empty.
   *
   * @param mirrorForRedAlliance whether or not to return the pose as mirrored across the field
   * @return the final pose of the trajectory.
   */
  public Optional<Pose2d> getFinalPose(boolean mirrorForRedAlliance) {
    if (samples.isEmpty()) {
      return Optional.empty();
    }
    return getFinalSample(mirrorForRedAlliance).map(sample -> sample.pose);
  }

  /**
   * Returns the total time of the trajectory (the timestamp of the last sample). This will return 0
   * if the trajectory is empty.
   *
   * @return the total time of the trajectory (the timestamp of the last sample)
   */
  public double getTotalTime() {
    return getFinalSample(false).map(sample -> sample.time).orElse(0.0);
  }

  /**
   * Returns the array of poses corresponding to the trajectory.
   *
   * @return the array of poses corresponding to the trajectory.
   */
  public Pose2d[] getPoses() {
    return samples.stream().map(sample -> sample.pose).toArray(Pose2d[]::new);
  }

  /**
   * Returns this trajectory, flipped to the other alliance according to the symmetry of the field.
   *
   * @return this trajectory, flipped to the other alliance according to the symmetry of the field.
   */
  public Trajectory<SampleType> flipped() {
    return transformed(ChoreoAllianceFlipUtil.getFlipper());
  }

  /**
   * Returns this trajectory, mirrored to the other alliance.
   *
   * @return this trajectory, mirrored to the other alliance.
   */
  public Trajectory<SampleType> mirrorX() {
    return transformed(ChoreoAllianceFlipUtil.getMirrorX());
  }

  /**
   * Returns this trajectory, mirrored left-to-right from the driver's perspective.
   *
   * @return this trajectory, mirrored left-to-right from the driver's perspective.
   */
  public Trajectory<SampleType> mirrorY() {
    return transformed(ChoreoAllianceFlipUtil.getMirrorY());
  }

  /**
   * Returns this trajectory, rotated 180 degrees around the field center.
   *
   * @return this trajectory, rotated 180 degrees around the field center.
   */
  public Trajectory<SampleType> rotateAround() {
    return transformed(ChoreoAllianceFlipUtil.getRotateAround());
  }

  private SampleType transform(SampleType sample, Flipper flipper) {
    return sampleType.cast(flipper.flip(sample));
  }

  private SampleType offset(SampleType sample, double amount) {
    if (sample instanceof DifferentialSample differential) {
      return sampleType.cast(
          new DifferentialSample(
              sample.time + amount,
              sample.pose,
              sample.velocity,
              sample.acceleration,
              differential.leftVelocity,
              differential.rightVelocity));
    }
    return sampleType.cast(
        new HolonomicSample(
            sample.time + amount, sample.pose, sample.velocity, sample.acceleration));
  }

  private Trajectory<SampleType> transformed(Flipper flipper) {
    return new Trajectory<>(
        name,
        sampleType,
        samples.stream().map(sample -> transform(sample, flipper)).toList(),
        splits,
        events);
  }

  /**
   * Returns a list of all events with the given name in the trajectory.
   *
   * @param eventName The name of the event.
   * @return A list of all events with the given name in the trajectory, if no events are found, an
   *     empty list is returned.
   */
  public List<EventMarker> getEvents(String eventName) {
    return events.stream().filter(event -> event.event.equals(eventName)).toList();
  }

  /**
   * Returns a choreo trajectory that represents the split of the trajectory at the given index.
   *
   * @param splitIndex the index of the split trajectory to return.
   * @return a choreo trajectory that represents the split of the trajectory at the given index.
   */
  public Optional<Trajectory<SampleType>> getSplit(int splitIndex) {
    // Assumption: splits.get(splitIndex) is a valid index of samples.
    if (splitIndex < 0 || splitIndex >= splits.size()) {
      return Optional.empty();
    }
    int start = splits.get(splitIndex);
    int end = splitIndex + 1 < splits.size() ? splits.get(splitIndex + 1) + 1 : samples.size();
    var sublist = samples.subList(start, end);
    // Empty section should not be achievable (would mean malformed splits array), but is handled
    // for safety
    if (sublist.size() == 0) {
      return Optional.of(
          new Trajectory<SampleType>(
              this.name + "[" + splitIndex + "]", sampleType, List.of(), List.of(), List.of()));
    }
    // Now we know sublist.size() >= 1
    double startTime = sublist.get(0).time;
    double endTime = sublist.get(sublist.size() - 1).time;
    return Optional.of(
        new Trajectory<SampleType>(
            this.name + "[" + splitIndex + "]",
            sampleType,
            sublist.stream().map(s -> offset(s, -startTime)).toList(),
            List.of(),
            events.stream()
                .filter(e -> e.timestamp >= startTime && e.timestamp <= endTime)
                .map(e -> e.offsetBy(-startTime))
                .toList()));
  }

  @Override
  public boolean equals(Object obj) {
    if (!(obj instanceof Trajectory<?>)) {
      return false;
    }

    var other = (Trajectory<?>) obj;
    return this.name.equals(other.name)
        && this.samples.equals(other.samples)
        && this.splits.equals(other.splits)
        && this.events.equals(other.events);
  }
}
