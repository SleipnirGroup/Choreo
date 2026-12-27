import {
  CropFree,
  Grid4x4,
  KeyboardArrowRight,
  KeyboardDoubleArrowRight,
  NearMe,
  Room,
  Route,
  ScatterPlot,
  SquareOutlined,
  Flip,
  StopCircleOutlined,
  SyncOutlined
} from "@mui/icons-material";
import type { JSXElementConstructor, ReactElement } from "react";
import Waypoint from "../assets/Waypoint";
import type {
  ConstraintData,
  ConstraintDataTypeMap,
  ConstraintKey,
  Expr,
  Rotation2d,
  Translation2d
} from "@choreo/document";
import type { ConstraintStore } from "./ConstraintStore";
import { WaypointData } from "./WaypointData";

export type { ConstraintData, ConstraintDataTypeMap, ConstraintKey };
export type ConstraintPropertyType =
  | Expr
  | Expr<Translation2d>
  | Expr<Rotation2d>;
export type ConstraintPropertyDefinition<P extends ConstraintPropertyType> = {
  name: string;
  description: string;
  defaultVal: P;
  kind: P extends Expr
    ? "scalar"
    : P extends Expr<Translation2d>
      ? "translation"
      : "rotation";
};
export type PropertyDefinitionList<P> = {
  [key in keyof P]: ConstraintPropertyDefinition<P[key] & ConstraintPropertyType>;
};
export type ConstraintDefinition<K extends ConstraintKey> = {
  type: K;
  name: string;
  shortName: string;
  icon: ReactElement<any, string | JSXElementConstructor<any>>;
  description: string;
  wptScope: boolean;
  sgmtScope: boolean;
  properties: PropertyDefinitionList<ConstraintDataTypeMap[K]>;
};
export type DataMap = {
  [K in ConstraintKey]: Extract<ConstraintData, { type: K }>;
};

export const ConstraintDefinitions: {
  [K in ConstraintKey]: ConstraintDefinition<K>;
} = {
  StopPoint: {
    type: "StopPoint",
    name: "Stop Point",
    shortName: "Stop",
    description: "Zero linear and angular velocity at waypoint",
    icon: <StopCircleOutlined />,
    properties: {},
    wptScope: true,
    sgmtScope: false
  },
  MaxLinearVelocity: {
    type: "MaxLinearVelocity",
    name: "Max Linear Velocity",
    shortName: "Max Velo",
    description: "Maximum Velocity",
    icon: <KeyboardArrowRight />,
    properties: {
      max: {
        name: "Max Velocity",
        description: "Maximum linear velocity of robot chassis",
        kind: "scalar",
        defaultVal: { exp: "3 m/s", val: 3 }
      }
    },
    wptScope: true,
    sgmtScope: true
  },
  MaxLinearAcceleration: {
    type: "MaxLinearAcceleration",
    name: "Max Linear Acceleration",
    shortName: "Max Acc",
    description: "Maximum Linear Acceleration",
    icon: <KeyboardDoubleArrowRight />,
    properties: {
      max: {
        name: "Max Acceleration",
        description: "Maximum Linear Acceleration of robot chassis",
        kind: "scalar",
        defaultVal: { exp: "3 m/s^2", val: 3 }
      }
    },
    wptScope: true,
    sgmtScope: true
  },
  MaxAngularVelocity: {
    type: "MaxAngularVelocity",
    name: "Max Angular Velocity",
    shortName: "Max Ang Vel",
    description: "Maximum Angular Velocity",
    icon: <SyncOutlined />,
    properties: {
      max: {
        name: "Max Angular Velocity",
        description: "Maximum Angular Velocity of robot chassis",
        kind: "scalar",
        defaultVal: { exp: "3 rad/s", val: 3 }
      }
    },
    wptScope: true,
    sgmtScope: true
  },
  PointAt: {
    type: "PointAt",
    name: "Point At",
    shortName: "Point At",
    description: "Face a specified point",
    icon: <NearMe />,
    properties: {
      target: {
        name: "Target",
        description: "The field position the robot should face",
        kind: "translation",
        defaultVal: { exp: "Translation(0 m, 0 m)", val: { x: 0, y: 0 } }
      },
      heading: {
        name: "Heading",
        description: "The robot-local direction that should face the target",
        kind: "rotation",
        defaultVal: { exp: "Rotation(0 rad)", val: { radians: 0 } }
      },
      tolerance: {
        name: "θ Tol.",
        description:
          "The allowable heading range relative to the direction to the point. Keep less than Pi.",
        kind: "scalar",
        defaultVal: { exp: "1 deg", val: Math.PI / 180.0 }
      }
    },
    wptScope: true,
    sgmtScope: true
  },
  Heading: {
    type: "Heading",
    name: "Heading",
    shortName: "Heading",
    description: "Keep the robot at a specified field heading",
    icon: <NearMe />,
    properties: {
      heading: {
        name: "Heading",
        description: "The required field heading",
        kind: "rotation",
        defaultVal: { exp: "Rotation(0 rad)", val: { radians: 0 } }
      },
      tolerance: {
        name: "Tolerance",
        description: "The allowable heading deviation",
        kind: "scalar",
        defaultVal: { exp: "1 deg", val: Math.PI / 180 }
      }
    },
    wptScope: true,
    sgmtScope: true
  }
};

export function createConstraintData<K extends ConstraintKey>(type: K): DataMap[K] {
  const data = { type };
  for (const [name, property] of Object.entries(
    ConstraintDefinitions[type].properties
  ) as [string, ConstraintPropertyDefinition<ConstraintPropertyType>][]) {
    Reflect.set(data, name, structuredClone(property.defaultVal));
  }
  return data as DataMap[K];
}

export const consts = Object.values(ConstraintDefinitions);

/* Navbar stuff */
export { WaypointData };
export const NavbarData: {
  [key: string]: {
    index: number;
    name: string;
    icon: ReactElement;
  };
} = Object.assign({}, WaypointData);
const waypointNavbarCount = Object.keys(NavbarData).length;
const constraintsIndices: number[] = [];
export const navbarIndexToConstraint: {
  [key: number]: typeof ConstraintStore;
} = {};
export const navbarIndexToConstraintDefinition: {
  [key: number]: ConstraintDefinition<any>;
} = {};
export const navbarIndexToConstraintKey: {
  [key: number]: ConstraintKey;
} = {};
{
  let constraintsOffset = Object.keys(NavbarData).length;
  Object.entries(ConstraintDefinitions).forEach(([key, data], _index) => {
    NavbarData[key] = {
      index: constraintsOffset,
      name: data.name,
      icon: data.icon
    };
    navbarIndexToConstraintDefinition[constraintsOffset] = data;
    navbarIndexToConstraintKey[constraintsOffset] = key as ConstraintKey;
    constraintsIndices.push(constraintsOffset);
    constraintsOffset++;
  });
}
const constraintNavbarCount = Object.keys(ConstraintDefinitions).length;

const eventMarkerCount = 1;
NavbarData.EventMarker = {
  index: Object.keys(NavbarData).length,
  name: "Event Marker",
  icon: <Room></Room>
};

/** An map of  */
export const NavbarLabels = (() => {
  const x: { [key: string]: number } = {};
  Object.entries(NavbarData).forEach(([key, _data], index) => {
    x[key] = index;
  });
  return x;
})();

/** An array of name-and-icon objects for the navbar */
export const NavbarItemData = (() => {
  const x: Array<{ name: string; icon: any }> = [];
  Object.entries(NavbarData).forEach(([_key, data], _index) => {
    x[data.index] = { name: data.name, icon: data.icon };
  });
  return x;
})();

const NavbarItemSections = [waypointNavbarCount, constraintNavbarCount];
NavbarItemSections.push(eventMarkerCount);

export const NavbarItemSectionEnds = NavbarItemSections.map((_s, idx) =>
  NavbarItemSections.slice(0, idx + 1).reduce((prev, cur) => prev + cur, -1)
);

/* ViewOptionsPanel items */
export const ViewData = {
  Field: {
    index: 0,
    name: "Field",
    icon: (
      <SquareOutlined style={{ transform: "scale(1.2, 0.6)" }}></SquareOutlined>
    ),
    default: true
  },
  Grid: {
    index: 1,
    name: "Grid",
    icon: <Grid4x4 />,
    default: false
  },
  Trajectory: {
    index: 2,
    name: "Trajectory",
    icon: <Route />,
    default: true
  },
  Samples: {
    index: 3,
    name: "Samples",
    icon: <ScatterPlot />,
    default: false
  },
  Waypoints: {
    index: 4,
    name: "Waypoints",
    icon: <Waypoint />,
    default: true
  },
  Focus: {
    index: 5,
    name: "Focus",
    icon: <CropFree />,
    default: false
  },
  FlippedPath: {
    index: 6,
    name: "Flipped Trajectory",
    icon: <Flip />,
    default: false
  }
};

export const ViewLayers = (() => {
  const x: { [key: string]: number } = {};
  Object.entries(ViewData).forEach(([key, _data], index) => {
    x[key] = index;
  });
  return x;
})();

export const ViewItemData = (() => {
  const x: Array<{ name: string; icon: any; default: boolean }> = [];
  Object.entries(ViewData).forEach(([_key, data], _index) => {
    x[data.index] = { name: data.name, icon: data.icon, default: data.default };
  });
  return x;
})();
export const ViewLayerDefaults = ViewItemData.map((layer) => layer.default);
export type ViewLayerType = typeof ViewLayers;

export const SETTINGS_TAB_NAMES = [
  "Robot Config",
  "Controls",
  "Code Generation"
] as const;
export const NUM_SETTINGS_TABS = SETTINGS_TAB_NAMES.length;
