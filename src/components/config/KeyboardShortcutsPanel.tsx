import ExpandMoreIcon from "@mui/icons-material/ExpandMore";
import {
  Accordion,
  AccordionDetails,
  AccordionSummary,
  Paper,
  Table,
  TableBody,
  TableCell,
  TableContainer,
  TableRow
} from "@mui/material";
import { Component } from "react";

type Props = object;

type State = object;

const isMac = navigator.userAgent.includes("Mac OS");
// These default to the Mac ⌘ key because it's easier to replace with Ctrl than vice versa
// All descriptions should be like "Rotate" or "Select", not "Selects"
const shortcuts = {
  Path: {
    "G, ⌘ + G": "Generate current path",
    Space: "Start/stop path playback",
    Escape: "Clear sidebar and navbar selection"
  },
  "Field View": {
    "Left Mouse Drag": "Pan around the field",
    "Scroll Wheel, Trackpad Scroll": "Zoom in or out of the field",
    "⌘ + =, ⌘ + -": "Zoom in or out",
    "⌘ + 0": "Fit waypoints in view",
    "Left Mouse Click": "Place the selected waypoint, constraint, or marker",
    "Right Mouse Click": "Add a waypoint or change a waypoint's type"
  },
  File: {
    "⌘ + N": "New File",
    "⌘ + O": "Open File",
    "⌘ + Z": "Undo",
    "⌘ + Shift + Z, ⌘ + Y": "Redo"
  },
  Waypoints: {
    "Left Arrow, Z": "Select previous waypoint in path",
    "Right Arrow, X": "Select next waypoint in path",
    "Delete/Backspace": "Delete selected waypoint or constraint",
    "1–9, 0, -": "Select a toolbar tool",
    "Shift + 1–4": "Change the selected waypoint type",
    F: "Add a waypoint at the selected pose or origin"
  },
  "Selected Waypoint Movement": {
    "Left Mouse Drag on Center": "Move Waypoint",
    "Left Mouse Drag on Edge": "Rotate Waypoint",
    Q: "Rotate 1/32 turn counterclockwise",
    E: "Rotate 1/32 turn clockwise",
    "Shift + Rotation Key": "Rotate by 1/8 turn instead of 1/32 turn",
    W: "Translate 0.1 m up (+Y)",
    A: "Translate 0.1 m left (-X)",
    S: "Translate 0.1 m down (-Y)",
    D: "Translate 0.1 m right (+X)",
    "Shift + Translation Key": "Translate by 0.5 m instead of 0.1 m"
  }
};

class KeyboardShortcutsPanel extends Component<Props, State> {
  rowGap = 16;
  render() {
    return (
      <div
        style={{
          fontSize: "2rem",
          marginTop: `${1 * this.rowGap}px`,
          marginBottom: `${1 * this.rowGap}px`,
          marginLeft: "8px",
          width: "max-content"
        }}
      >
        {Object.entries(shortcuts).map((entry) => (
          <Accordion disableGutters key={entry[0]}>
            <AccordionSummary expandIcon={<ExpandMoreIcon />}>
              {entry[0].toUpperCase()}
            </AccordionSummary>
            <AccordionDetails>
              <TableContainer
                component={Paper}
                sx={{ backgroundColor: "var(--background-light-gray)" }}
              >
                <Table size="small" aria-label="simple table">
                  <TableBody>
                    {Object.entries(entry[1]).map((entry) => (
                      <TableRow
                        key={entry[0]}
                        sx={{
                          "&:last-child td, &:last-child th": { border: 0 }
                        }}
                      >
                        <TableCell>{entry[1]}</TableCell>
                        <TableCell component="th" scope="row" align="right">
                          {isMac ? entry[0] : entry[0].replaceAll("⌘", "Ctrl")}
                        </TableCell>
                      </TableRow>
                    ))}
                  </TableBody>
                </Table>
              </TableContainer>
            </AccordionDetails>
          </Accordion>
        ))}
      </div>
    );
  }
}
export default KeyboardShortcutsPanel;
