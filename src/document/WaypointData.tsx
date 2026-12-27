import { Circle, CircleOutlined, Explore } from "@mui/icons-material";
import type { ReactElement } from "react";
import Waypoint from "../assets/Waypoint";

export const WaypointData: Record<
  string,
  { index: number; name: string; icon: ReactElement }
> = {
  FullWaypoint: {
    index: 0,
    name: "Pose Waypoint",
    icon: <Waypoint />
  },
  TranslationWaypoint: {
    index: 1,
    name: "Translation Waypoint",
    icon: <Circle />
  },
  EmptyWaypoint: {
    index: 2,
    name: "Empty Waypoint",
    icon: <CircleOutlined />
  },
  HeadingWaypoint: {
    index: 3,
    name: "Heading Waypoint",
    icon: <Explore />
  }
};
