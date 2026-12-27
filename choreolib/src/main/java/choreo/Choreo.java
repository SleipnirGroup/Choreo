// Copyright (c) Choreo contributors

package choreo;

import static org.wpilib.util.Alert.Level.HIGH;
import static org.wpilib.util.ErrorMessages.requireNonNullParam;

import choreo.trajectory.EventMarker;
import choreo.trajectory.Trajectory;
import choreo.util.ChoreoAlert;
import choreo.util.ChoreoAlert.*;
import choreo.util.TrajSchemaVersion;
import com.google.gson.Gson;
import com.google.gson.JsonArray;
import com.google.gson.JsonElement;
import com.google.gson.JsonObject;
import com.google.gson.JsonParseException;
import com.google.gson.JsonPrimitive;
import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.NoSuchFileException;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Optional;
import java.util.function.BiConsumer;
import org.wpilib.driverstation.DriverStationErrors;
import org.wpilib.hardware.hal.HAL;
import org.wpilib.math.geometry.Pose2d;
import org.wpilib.math.geometry.Rotation2d;
import org.wpilib.math.kinematics.ChassisAccelerations;
import org.wpilib.math.kinematics.ChassisVelocities;
import org.wpilib.math.trajectory.DifferentialSample;
import org.wpilib.math.trajectory.HolonomicSample;
import org.wpilib.system.Filesystem;
import org.wpilib.util.Alert.Level;

/** Utilities to load and follow Choreo Trajectories */
public final class Choreo {
  private static final Gson GSON = new Gson();
  private static final String TRAJECTORY_FILE_EXTENSION = ".traj";
  private static final int TRAJ_SCHEMA_VERSION = TrajSchemaVersion.TRAJ_SCHEMA_VERSION;
  private static final MultiAlert cantFindTrajectory =
      ChoreoAlert.multiAlert(causes -> "Could not find trajectory files: " + causes, HIGH);
  private static final MultiAlert cantParseTrajectory =
      ChoreoAlert.multiAlert(causes -> "Could not parse trajectory files: " + causes, Level.HIGH);

  private static File CHOREO_DIR = new File(Filesystem.getDeployDirectory(), "choreo");

  /** This should only be used for unit testing. */
  static void setChoreoDir(File choreoDir) {
    CHOREO_DIR = choreoDir;
  }

  /**
   * This interface exists as a type alias. A TrajectoryLogger has a signature of ({@link
   * Trajectory}, {@link Boolean})-&gt;void, where the function consumes a trajectory and a boolean
   * indicating whether the trajectory is starting or finishing.
   *
   * @param <ST> WPILib DifferentialSample or HolonomicSample.
   */
  public interface TrajectoryLogger<ST extends HolonomicSample>
      extends BiConsumer<Trajectory<ST>, Boolean> {}

  /** Default constructor. */
  private Choreo() {
    throw new UnsupportedOperationException("This is a utility class!");
  }

  /**
   * Load a trajectory from the deploy directory. Choreolib expects .traj files to be placed in
   * src/main/deploy/choreo/[trajectoryName].traj.
   *
   * @param <SampleType> The type of samples in the trajectory.
   * @param trajectoryName The path name in Choreo, which matches the file name in the deploy
   *     directory, file extension is optional.
   * @return The loaded trajectory, or `Optional.empty()` if the trajectory could not be loaded.
   */
  @SuppressWarnings("unchecked")
  public static <SampleType extends HolonomicSample>
      Optional<Trajectory<SampleType>> loadTrajectory(String trajectoryName) {
    requireNonNullParam(trajectoryName, "trajectoryName", "Choreo.loadTrajectory");

    if (trajectoryName.endsWith(TRAJECTORY_FILE_EXTENSION)) {
      trajectoryName =
          trajectoryName.substring(0, trajectoryName.length() - TRAJECTORY_FILE_EXTENSION.length());
    }
    File trajectoryFile = new File(CHOREO_DIR, trajectoryName + TRAJECTORY_FILE_EXTENSION);
    try {
      String str = Files.readString(trajectoryFile.toPath());
      Trajectory<SampleType> trajectory = (Trajectory<SampleType>) loadTrajectoryString(str);
      return Optional.of(trajectory);
    } catch (NoSuchFileException ex) {
      cantFindTrajectory.addCause(trajectoryFile.toString());
    } catch (JsonParseException ex) {
      cantParseTrajectory.addCause(trajectoryFile.toString());
      DriverStationErrors.reportError(ex.getMessage(), false);
    } catch (IOException ex) {
      cantParseTrajectory.addCause(trajectoryFile.toString());
      DriverStationErrors.reportError(ex.getMessage(), ex.getStackTrace());
    }
    return Optional.empty();
  }

  /**
   * Fetches the names of all available trajectories in the deploy directory.
   *
   * @return A list of all available trajectory names.
   */
  public static String[] availableTrajectories() {
    List<String> trajectories = new ArrayList<>();
    File[] files = CHOREO_DIR.listFiles();
    if (files != null) {
      for (File file : files) {
        if (file.getName().endsWith(TRAJECTORY_FILE_EXTENSION)) {
          trajectories.add(
              file.getName()
                  .substring(0, file.getName().length() - TRAJECTORY_FILE_EXTENSION.length()));
        }
      }
    }
    return trajectories.toArray(new String[0]);
  }

  /**
   * Load a trajectory from a string.
   *
   * @param trajectoryJsonString The JSON string.
   * @return The loaded trajectory.
   * @throws JsonParseException if the trajectory is invalid.
   */
  static Trajectory<? extends HolonomicSample> loadTrajectoryString(String trajectoryJsonString) {
    JsonObject document =
        object(GSON.fromJson(trajectoryJsonString, JsonElement.class), "document");
    String name = string(document.get("name"), "name");
    if (number(document.get("version"), "version") != TRAJ_SCHEMA_VERSION) {
      throw new JsonParseException(name + ".traj: Expected version " + TRAJ_SCHEMA_VERSION);
    }
    JsonObject output = object(document.get("output"), "output");
    String sampleType = string(output.get("sampleType"), "sampleType");
    if (!sampleType.equals("Holonomic") && !sampleType.equals("Differential")) {
      throw new JsonParseException(name + ".traj: Unknown sample type " + sampleType);
    }
    boolean differential = sampleType.equals("Differential");
    JsonArray rawSamples =
        array(object(output.get("trajectory"), "trajectory").get("samples"), "samples");
    List<HolonomicSample> samples = new ArrayList<>();
    for (JsonElement element : rawSamples) {
      JsonObject raw = object(element, "sample");
      JsonObject pose = object(raw.get("pose"), "pose");
      JsonObject translation = object(pose.get("translation"), "translation");
      JsonObject rotation = object(pose.get("rotation"), "rotation");
      JsonObject velocity = object(raw.get("velocity"), "velocity");
      JsonObject acceleration = object(raw.get("acceleration"), "acceleration");
      double time = number(raw.get("time"), "time");
      Pose2d samplePose =
          new Pose2d(
              number(translation.get("x"), "pose x"),
              number(translation.get("y"), "pose y"),
              Rotation2d.fromRadians(number(rotation.get("radians"), "pose rotation")));
      ChassisVelocities sampleVelocity =
          new ChassisVelocities(
              number(velocity.get("vx"), "velocity vx"),
              number(velocity.get("vy"), "velocity vy"),
              number(velocity.get("omega"), "velocity omega"));
      ChassisAccelerations sampleAcceleration =
          new ChassisAccelerations(
              number(acceleration.get("ax"), "acceleration ax"),
              number(acceleration.get("ay"), "acceleration ay"),
              number(acceleration.get("alpha"), "acceleration alpha"));
      if (differential) {
        samples.add(
            new DifferentialSample(
                time,
                samplePose,
                sampleVelocity,
                sampleAcceleration,
                number(raw.get("leftVelocity"), "left velocity"),
                number(raw.get("rightVelocity"), "right velocity")));
      } else {
        samples.add(new HolonomicSample(time, samplePose, sampleVelocity, sampleAcceleration));
      }
    }
    if (samples.size() < 2 || samples.get(0).time != 0) {
      throw new JsonParseException(name + ".traj: Invalid sample timestamps");
    }
    for (int i = 1; i < samples.size(); i++) {
      if (samples.get(i - 1).time > samples.get(i).time) {
        throw new JsonParseException(name + ".traj: Invalid sample timestamps");
      }
    }

    JsonArray intervals = array(output.get("intervals"), "intervals");
    if (intervals.size() == 0) {
      throw new JsonParseException(name + ".traj: No interval counts");
    }
    List<Integer> waypointIndices = new ArrayList<>();
    waypointIndices.add(0);
    long count = 0;
    for (JsonElement interval : intervals) {
      int value = integer(interval, "interval count");
      if (value < 1 || (count += value) >= samples.size()) {
        throw new JsonParseException(name + ".traj: Invalid interval counts");
      }
      waypointIndices.add((int) count);
    }
    if (count + 1 != samples.size()) {
      throw new JsonParseException(name + ".traj: Interval counts do not match samples");
    }
    JsonArray waypointTimes = array(output.get("waypoints"), "waypoints");
    if (waypointTimes.size() != waypointIndices.size()) {
      throw new JsonParseException(name + ".traj: Invalid waypoint timestamps");
    }
    for (int i = 0; i < waypointIndices.size(); i++) {
      if (number(waypointTimes.get(i), "waypoint time")
          != samples.get(waypointIndices.get(i)).time) {
        throw new JsonParseException(name + ".traj: Waypoint timestamps do not match samples");
      }
    }
    List<Integer> splits = new ArrayList<>();
    for (JsonElement split : array(output.get("splits"), "splits")) {
      splits.add(integer(split, "split"));
    }
    if (splits.isEmpty() || splits.get(0) != 0) {
      splits.add(0, 0);
    }
    for (int i = 0; i < splits.size(); i++) {
      int split = splits.get(i);
      if (!waypointIndices.subList(0, waypointIndices.size() - 1).contains(split)
          || (i > 0 && splits.get(i - 1) >= split)) {
        throw new JsonParseException(name + ".traj: Invalid split indices");
      }
    }

    List<EventMarker> events = new ArrayList<>();
    for (JsonElement element : array(document.get("events"), "events")) {
      JsonObject event = object(element, "event");
      String eventName = string(event.get("name"), "event name");
      if (eventName.isEmpty() || !eventName.equals(eventName.trim())) {
        throw new JsonParseException(name + ".traj: Invalid event name");
      }
      JsonElement enabled = event.get("enabled");
      if (enabled == null
          || !enabled.isJsonPrimitive()
          || !enabled.getAsJsonPrimitive().isBoolean()) {
        throw new JsonParseException(name + ".traj: Invalid event enabled flag");
      }
      if (!enabled.getAsBoolean()) {
        continue;
      }
      JsonObject from = object(event.get("from"), "event from");
      JsonElement anchor = from.get("targetTime");
      JsonElement offset = object(from.get("offset"), "event offset").get("val");
      if (anchor == null || offset == null) {
        throw new JsonParseException(name + ".traj: Missing event anchor or offset");
      }
      if (anchor.isJsonNull() || offset.isJsonNull()) {
        DriverStationErrors.reportWarning(
            name + ".traj: Skipping unresolved event " + eventName, false);
        continue;
      }
      double timestamp = number(anchor, "event anchor") + number(offset, "event offset");
      if (!Double.isFinite(timestamp)) {
        throw new JsonParseException(name + ".traj: Invalid event timestamp");
      }
      if (timestamp >= samples.get(0).time && timestamp <= samples.get(samples.size() - 1).time) {
        events.add(new EventMarker(timestamp, eventName));
      }
    }
    if (differential) {
      HAL.reportUsage("ChoreoTrajectory", 2, "Differential");
      return new Trajectory<>(
          name,
          DifferentialSample.class,
          samples.stream().map(DifferentialSample.class::cast).toList(),
          splits,
          events);
    }
    HAL.reportUsage("ChoreoTrajectory", 1, "Holonomic");
    return new Trajectory<>(name, HolonomicSample.class, samples, splits, events);
  }

  private static JsonObject object(JsonElement value, String field) {
    if (value == null || !value.isJsonObject()) {
      throw new JsonParseException(field + " must be an object");
    }
    return value.getAsJsonObject();
  }

  private static JsonArray array(JsonElement value, String field) {
    if (value == null || !value.isJsonArray()) {
      throw new JsonParseException(field + " must be an array");
    }
    return value.getAsJsonArray();
  }

  private static String string(JsonElement value, String field) {
    if (value == null || !value.isJsonPrimitive() || !value.getAsJsonPrimitive().isString()) {
      throw new JsonParseException(field + " must be a string");
    }
    return value.getAsString();
  }

  private static double number(JsonElement value, String field) {
    if (value == null || !value.isJsonPrimitive() || !value.getAsJsonPrimitive().isNumber()) {
      throw new JsonParseException(field + " must be a finite number");
    }
    double result = value.getAsDouble();
    if (!Double.isFinite(result)) {
      throw new JsonParseException(field + " must be a finite number");
    }
    return result;
  }

  private static int integer(JsonElement value, String field) {
    if (value == null || !value.isJsonPrimitive()) {
      throw new JsonParseException(field + " must be an integer");
    }
    JsonPrimitive primitive = value.getAsJsonPrimitive();
    if (!primitive.isNumber() || !primitive.getAsString().matches("-?(0|[1-9][0-9]*)")) {
      throw new JsonParseException(field + " must be an integer");
    }
    try {
      return Integer.parseInt(primitive.getAsString());
    } catch (NumberFormatException exception) {
      throw new JsonParseException(field + " is out of range", exception);
    }
  }

  /**
   * A utility for caching loaded trajectories. This allows for loading trajectories only once, and
   * then reusing them.
   */
  public static class TrajectoryCache {
    private final Map<String, Trajectory<?>> cache;

    /** Creates a new TrajectoryCache with a normal {@link HashMap} as the cache. */
    public TrajectoryCache() {
      cache = new HashMap<>();
    }

    /**
     * Creates a new TrajectoryCache with a custom cache.
     *
     * <p>this could be useful if you want to use a concurrent map or a map with a maximum size.
     *
     * @param cache The cache to use.
     */
    public TrajectoryCache(Map<String, Trajectory<?>> cache) {
      requireNonNullParam(cache, "cache", "TrajectoryCache.<init>");
      this.cache = cache;
    }

    /**
     * Load a trajectory from the deploy directory. Choreolib expects .traj files to be placed in
     * src/main/deploy/choreo/[trajectoryName].traj.
     *
     * <p>This method will cache the loaded trajectory and reused it if it is requested again.
     *
     * @param trajectoryName the path name in Choreo, which matches the file name in the deploy
     *     directory, file extension is optional.
     * @return the loaded trajectory, or `Optional.empty()` if the trajectory could not be loaded.
     * @see Choreo#loadTrajectory(String)
     */
    public Optional<? extends Trajectory<?>> loadTrajectory(String trajectoryName) {
      requireNonNullParam(trajectoryName, "trajectoryName", "TrajectoryCache.loadTrajectory");
      if (cache.containsKey(trajectoryName)) {
        return Optional.of(cache.get(trajectoryName));
      } else {
        return Choreo.loadTrajectory(trajectoryName)
            .map(
                trajectory -> {
                  cache.put(trajectoryName, trajectory);
                  return trajectory;
                });
      }
    }

    /**
     * Load a section of a split trajectory from the deploy directory. Choreolib expects .traj files
     * to be placed in src/main/deploy/choreo/[trajectoryName].traj.
     *
     * <p>This method will cache the loaded trajectory and reused it if it is requested again. The
     * trajectory that is split off of will also be cached.
     *
     * @param trajectoryName the path name in Choreo, which matches the file name in the deploy
     *     directory, file extension is optional.
     * @param splitIndex the index of the split trajectory to load
     * @return the loaded trajectory, or `Optional.empty()` if the trajectory could not be loaded.
     * @see Choreo#loadTrajectory(String)
     */
    public Optional<? extends Trajectory<?>> loadTrajectory(String trajectoryName, int splitIndex) {
      requireNonNullParam(trajectoryName, "trajectoryName", "TrajectoryCache.loadTrajectory");
      // make the key something that could never possibly be a valid trajectory name
      String key = trajectoryName + ".:." + splitIndex;
      if (cache.containsKey(key)) {
        return Optional.of(cache.get(key));
      } else if (cache.containsKey(trajectoryName)) {
        return cache
            .get(trajectoryName)
            .getSplit(splitIndex)
            .map(
                trajectory -> {
                  cache.put(key, trajectory);
                  return trajectory;
                });
      } else {
        return Choreo.loadTrajectory(trajectoryName)
            .flatMap(
                trajectory -> {
                  cache.put(trajectoryName, trajectory);
                  return trajectory
                      .getSplit(splitIndex)
                      .map(
                          split -> {
                            cache.put(key, split);
                            return split;
                          });
                });
      }
    }

    /** Clear the cache. */
    public void clear() {
      cache.clear();
    }
  }
}
