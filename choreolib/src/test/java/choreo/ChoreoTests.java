// Copyright (c) Choreo contributors

package choreo;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertInstanceOf;
import static org.junit.jupiter.api.Assertions.assertThrows;
import static org.junit.jupiter.api.Assertions.assertTrue;
import static org.junit.jupiter.api.Assumptions.assumeTrue;

import com.google.gson.JsonObject;
import com.google.gson.JsonParseException;
import com.google.gson.JsonParser;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.concurrent.TimeUnit;
import org.junit.jupiter.api.BeforeAll;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.io.TempDir;
import org.wpilib.hardware.hal.HAL;
import org.wpilib.math.trajectory.DifferentialSample;
import org.wpilib.math.trajectory.HolonomicSample;

public class ChoreoTests {
  private static final String TRAJECTORY =
      """
      {
        "name": "Path",
        "version": 4,
        "output": {
          "sampleType": "Holonomic",
          "intervals": [1, 1],
          "waypoints": [0, 1, 2],
          "splits": [0, 1],
          "trajectory": {
            "samples": [
              {"time":0,"pose":{"translation":{"x":0,"y":0},"rotation":{"radians":0}},
               "velocity":{"vx":1,"vy":0,"omega":0},"acceleration":{"ax":0,"ay":0,"alpha":0}},
              {"time":1,"pose":{"translation":{"x":1,"y":0},"rotation":{"radians":0}},
               "velocity":{"vx":1,"vy":0,"omega":0},"acceleration":{"ax":0,"ay":0,"alpha":0}},
              {"time":2,"pose":{"translation":{"x":2,"y":0},"rotation":{"radians":0}},
               "velocity":{"vx":1,"vy":0,"omega":0},"acceleration":{"ax":0,"ay":0,"alpha":0}}
            ]
          }
        },
        "events": [
          {"name":"Middle","enabled":true,"from":{"targetTime":1,"offset":{"val":0}}},
          {"name":"Offset","enabled":true,"from":{"targetTime":1,"offset":{"val":0.5}}},
          {"name":"Disabled","enabled":false},
          {"name":"Unresolved","enabled":true,"from":{"targetTime":null,"offset":{"val":0}}},
          {"name":"OutOfRange","enabled":true,"from":{"targetTime":2,"offset":{"val":1}}}
        ]
      }
      """;

  @BeforeAll
  static void initializeHal() {
    assertTrue(HAL.initialize());
  }

  @Test
  void loadsHolonomicSamplesEventsAndSplits() {
    var trajectory = Choreo.loadTrajectoryString(TRAJECTORY);
    assertEquals(HolonomicSample.class, trajectory.samples().getFirst().getClass());
    assertEquals(3, trajectory.samples().size());
    assertEquals(0.5, trajectory.sampleAt(0.5, false).orElseThrow().pose.getX(), 1e-9);
    assertEquals(2, trajectory.events().size());
    var split = trajectory.getSplit(1).orElseThrow();
    assertEquals(0, split.samples().getFirst().time, 1e-9);
    assertEquals(1, split.getTotalTime(), 1e-9);
    assertEquals(2, split.events().size());
    assertEquals(0, split.events().get(0).timestamp, 1e-9);
    assertEquals(0.5, split.events().get(1).timestamp, 1e-9);
  }

  @Test
  void loadsAndInterpolatesDifferentialSamples() {
    JsonObject document = JsonParser.parseString(TRAJECTORY).getAsJsonObject();
    JsonObject output = document.getAsJsonObject("output");
    output.addProperty("sampleType", "Differential");
    for (var element : output.getAsJsonObject("trajectory").getAsJsonArray("samples")) {
      element.getAsJsonObject().addProperty("leftVelocity", 1);
      element.getAsJsonObject().addProperty("rightVelocity", 1);
    }
    var trajectory = Choreo.loadTrajectoryString(document.toString());
    assertInstanceOf(DifferentialSample.class, trajectory.samples().getFirst());
    var middle =
        assertInstanceOf(DifferentialSample.class, trajectory.sampleAt(0.5, false).orElseThrow());
    assertEquals(0.5, middle.pose.getX(), 1e-6);
    assertEquals(1, middle.leftVelocity, 1e-9);
    assertEquals(1, middle.rightVelocity, 1e-9);
    assertInstanceOf(DifferentialSample.class, trajectory.mirrorX().samples().getFirst());
  }

  @Test
  void rejectsMalformedOutput() {
    assertThrows(
        JsonParseException.class,
        () -> Choreo.loadTrajectoryString(TRAJECTORY.replace("\"version\": 4", "\"version\": 3")));
    assertThrows(
        JsonParseException.class,
        () ->
            Choreo.loadTrajectoryString(
                TRAJECTORY.replace("\"intervals\": [1, 1]", "\"intervals\": [2, 1]")));
    assertThrows(
        JsonParseException.class,
        () ->
            Choreo.loadTrajectoryString(
                TRAJECTORY.replace("\"waypoints\": [0, 1, 2]", "\"waypoints\": [0, 1.5, 2]")));
    assertThrows(
        JsonParseException.class,
        () ->
            Choreo.loadTrajectoryString(
                TRAJECTORY.replace("\"splits\": [0, 1]", "\"splits\": [0, 2]")));
    assertThrows(
        JsonParseException.class,
        () -> Choreo.loadTrajectoryString(TRAJECTORY.replace("\"vx\":1", "\"vx\":1e309")));
    assertThrows(
        JsonParseException.class,
        () ->
            Choreo.loadTrajectoryString(
                TRAJECTORY.replace(
                    "\"sampleType\": \"Holonomic\"", "\"sampleType\": \"Mecanum\"")));
  }

  @Test
  void loadsActualGeneratorOutput(@TempDir Path directory) throws Exception {
    String generator = System.getenv("CHOREO_GENERATOR");
    String fixture = System.getenv("CHOREO_GENERATOR_FIXTURE");
    assumeTrue(generator != null && fixture != null);
    run(directory, fixture, directory.toString());
    JsonObject project =
        JsonParser.parseString(Files.readString(directory.resolve("schema-project.json")))
            .getAsJsonObject();
    JsonObject trajectory =
        JsonParser.parseString(Files.readString(directory.resolve("schema-trajectory.json")))
            .getAsJsonObject();
    var waypoints = trajectory.getAsJsonObject("params").getAsJsonArray("waypoints");
    waypoints.get(0).getAsJsonObject().addProperty("intervals", 10);
    waypoints.get(0).getAsJsonObject().addProperty("overrideIntervals", true);
    waypoints
        .get(1)
        .getAsJsonObject()
        .getAsJsonObject("pose")
        .getAsJsonObject("val")
        .getAsJsonObject("translation")
        .addProperty("x", 1);
    Path trajectoryPath = directory.resolve("input.traj");
    Files.writeString(trajectoryPath, trajectory.toString());
    for (boolean differential : new boolean[] {false, true}) {
      if (differential) {
        JsonObject config = project.getAsJsonObject("config");
        config.addProperty("driveType", "Differential");
        config.remove("swerve");
        JsonObject drive = new JsonObject();
        drive.addProperty("trackwidth", 0.6);
        config.add("differential", drive);
      }
      Path projectPath = directory.resolve("input.chor");
      Path outputPath = directory.resolve("output.traj");
      Files.writeString(projectPath, project.toString());
      run(
          directory,
          generator,
          "--chor",
          projectPath.toString(),
          "--trajectory",
          trajectoryPath.toString(),
          "--output",
          outputPath.toString());
      var loaded = Choreo.loadTrajectoryString(Files.readString(outputPath));
      assertEquals(11, loaded.samples().size());
      assertEquals(
          differential ? DifferentialSample.class : HolonomicSample.class,
          loaded.samples().getFirst().getClass());
    }
  }

  private static void run(Path directory, String... command) throws Exception {
    Path log = directory.resolve("native.log");
    Process process =
        new ProcessBuilder(command).redirectErrorStream(true).redirectOutput(log.toFile()).start();
    if (!process.waitFor(120, TimeUnit.SECONDS)) {
      process.destroyForcibly();
      throw new AssertionError("Native command timed out: " + command[0]);
    }
    String output = Files.readString(log);
    assertEquals(0, process.exitValue(), "Native command failed: " + output);
  }
}
