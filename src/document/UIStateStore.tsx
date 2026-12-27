import { window as tauriWindow } from "@tauri-apps/api";
import { getVersion } from "@tauri-apps/api/app";
import { Instance, types } from "mobx-state-tree";
import {
  PathGradient,
  PathGradients
} from "../components/config/robotconfig/PathGradient";
import LocalStorageKeys from "../util/LocalStorageKeys";
import type { ConstraintKey } from "./UIData";
import {
  NUM_SETTINGS_TABS,
  NavbarData,
  NavbarItemSectionEnds,
  NavbarLabels,
  ViewItemData,
  navbarIndexToConstraint,
  navbarIndexToConstraintDefinition,
  navbarIndexToConstraintKey
} from "./UIData";
import { tracing } from "./tauriTracing";
import { CustomFieldData } from "./schema/DocumentTypes";
import { defaultFieldData } from "../components/field/svg/fields/JSONFieldImage";

export enum SavingState {
  SAVED = "saved",
  SAVING = "saving",
  ERROR = "error",
  NO_LOCATION = "noLocation"
}
export const UIStateStore = types
  .model("UIStateStore", {
    customField: types.frozen<CustomFieldData>(defaultFieldData),
    //The transform matrix between mouse event clientX/Y and field coordinates
    fieldMatrix: types.frozen<DOMMatrix>(
      //identity, because there's apparently no factory for it
      DOMMatrix.fromFloat32Array(
        Float32Array.from([1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1])
      )
    ),
    fieldScalingFactor: 0.02,
    projectName: types.maybe(types.string),
    projectDir: types.maybe(types.string),
    projectSaveTime: types.maybe(types.Date),
    projectSavingState: types.enumeration<SavingState>(
      Object.values(SavingState)
    ),
    waypointPanelOpen: false,
    isViewOptionsPanelOpen: false,
    robotConfigOpen: false,
    mainMenuOpen: false,
    variablesPanelOpen: false,
    batchGenerating: false,
    settingsTab: types.refinement(
      types.integer,
      (i) => i >= 0 && i < NUM_SETTINGS_TABS
    ),
    pathAnimationTimestamp: 0,
    layers: types.refinement(
      types.array(types.boolean),
      (arr) => arr?.length == ViewItemData.length
    ),
    selectedNavbarItem: NavbarLabels.FullWaypoint,
    selectedPathGradient: types.maybe(
      types.union(
        ...Object.keys(PathGradients).map((key) => types.literal(key))
      )
    ),

    contextMenuSelectedWaypoint: types.maybe(types.number),
    contextMenuWaypointType: types.maybe(types.number),
    contextMenuMouseSelection: types.maybe(types.array(types.number)), // [clientX, clientY] from `MouseEvent`

    trajSearchQuery: types.maybe(types.string),
    trajSearchRegex: false,
    sortAlphabetical: false
  })
  .views((self: any) => {
    return {
      get hasSaveLocation() {
        return self.projectName !== undefined && self.projectDir !== undefined;
      },
      getSelectedConstraint() {
        return navbarIndexToConstraint[self.selectedNavbarItem] ?? undefined;
      },
      getSelectedConstraintDefinition() {
        return (
          navbarIndexToConstraintDefinition[self.selectedNavbarItem] ??
          undefined
        );
      },

      getSelectedConstraintKey(): ConstraintKey {
        return navbarIndexToConstraintKey[self.selectedNavbarItem] ?? undefined;
      },
      isNavbarWaypointSelected() {
        return (
          self.selectedNavbarItem == NavbarLabels.FullWaypoint ||
          self.selectedNavbarItem == NavbarLabels.TranslationWaypoint ||
          self.selectedNavbarItem == NavbarLabels.EmptyWaypoint ||
          self.selectedNavbarItem == NavbarLabels.HeadingWaypoint
        );
      },
      isConstraintSelected() {
        return (
          self.selectedNavbarItem > NavbarItemSectionEnds[0] &&
          self.selectedNavbarItem <= NavbarItemSectionEnds[1]
        );
      },
      isEventMarkerSelected() {
        return self.selectedNavbarItem == NavbarData.EventMarker.index;
      },
      visibleLayersOnly() {
        return self.layers.flatMap((visible: boolean, index: number) => {
          if (visible) {
            return [index];
          }
          return [];
        });
      },
      async updateWindowTitle() {
        await tauriWindow
          .getCurrentWindow()
          .setTitle(
            `Choreo ${await getVersion()} - ${self.projectName ?? "Untitled"}`
          )
          .catch(tracing.error);
      }
    };
  })
  .actions((self: any) => ({
    setCustomFieldData(data: CustomFieldData) {
      self.customField = data;
    },
    setFieldMatrix(matrix: DOMMatrix) {
      self.fieldMatrix = matrix;
    },
    setMainMenuOpen(open: boolean) {
      self.mainMenuOpen = open;
    },
    setRobotConfigOpen(open: boolean) {
      self.robotConfigOpen = open;
    },
    setSettingsTab(tab: number) {
      if (tab >= 0 && tab < NUM_SETTINGS_TABS) {
        self.settingsTab = tab;
      }
    },
    toggleMainMenu() {
      self.mainMenuOpen = !self.mainMenuOpen;
    },
    setProjectSavingState(state: SavingState) {
      self.projectSavingState = state;
    },
    setProjectSavingTime(time: Date | undefined) {
      self.projectSaveTime = time;
    },
    setFieldScalingFactor(metersPerPixel: number) {
      self.fieldScalingFactor = metersPerPixel;
    },
    setProjectName(name: string | undefined) {
      self.projectName = name;
      self.updateWindowTitle();
    },
    setSaveFileDir(dir: string | undefined) {
      self.projectDir = dir;
    },
    setWaypointPanelOpen(open: boolean) {
      self.waypointPanelOpen = open;
    },
    setViewOptionsPanelOpen(open: boolean) {
      self.isViewOptionsPanelOpen = open;
    },
    setVariablesPanelOpen(open: boolean) {
      self.variablesPanelOpen = open;
    },
    setBatchGenerating(running: boolean) {
      self.batchGenerating = running;
    },
    setPathAnimationTimestamp(time: number) {
      self.pathAnimationTimestamp = time;
    },

    setLayerVisible(layer: number, visible: boolean) {
      self.layers.length = Math.max(layer + 1, self.layers.length);
      self.layers[layer] = visible;
    },
    setVisibleLayers(visibleLayers: number[]) {
      self.layers.fill(false);
      visibleLayers.forEach((layer) => {
        self.layers.length = Math.max(layer + 1, self.layers.length);
        self.layers[layer] = true;
      });
    },
    setSelectedNavbarItem(item: number) {
      self.selectedNavbarItem = item;
    },
    setSelectedPathGradient(pathGradient: PathGradient) {
      self.selectedPathGradient = pathGradient.name;
      this._saveSelectedPathGradientToLocalStorage();
    },
    _saveSelectedPathGradientToLocalStorage() {
      localStorage.setItem(
        LocalStorageKeys.PATH_GRADIENT,
        self.selectedPathGradient
      );
    },
    loadPathGradientFromLocalStorage() {
      self.selectedPathGradient =
        localStorage.getItem(LocalStorageKeys.PATH_GRADIENT) ??
        PathGradients.LinearVelocity.name;
    },
    setContextMenuSelectedWaypoint(waypointIndex: number | undefined) {
      self.contextMenuSelectedWaypoint = waypointIndex;
    },
    setContextMenuWaypointType(waypointType: number | undefined) {
      self.contextMenuWaypointType = waypointType;
    },
    setContextMenuMouseSelection(mouseSelection: MouseEvent | undefined) {
      self.contextMenuMouseSelection = mouseSelection
        ? [mouseSelection.clientX, mouseSelection.clientY]
        : undefined;
    },
    setTrajSearchQuery(query: string) {
      self.trajSearchQuery = query;
    },
    toggleTrajSearchRegex() {
      self.trajSearchRegex = !self.trajSearchRegex;
    },
    toggleSortAlphabetical() {
      self.sortAlphabetical = !self.sortAlphabetical;
    }
  }));
export type IUIStateStore = Instance<typeof UIStateStore>;
