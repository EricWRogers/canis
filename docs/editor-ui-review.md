# Canis desktop editor review

The main usability issue was space above the work area. At 1280 × 720 the Scene toolbar could scroll horizontally and the bottom Console could show controls without a readable log entry. The revised layout keeps common commands visible, moves detailed timings into the FPS tooltip, and gives the Console a single row of controls.

The review covered the 15 panels in **Windows**, plus the Sprite Editor and Release Build dialog. Checks used the Linux desktop editor, a 1440 × 900 workspace and a 1280 × 720 workspace. The smaller workspace was checked in both light and dark themes. These were visual and interaction checks, not full functional tests of every command.

| Window | What was checked | Result |
| --- | --- | --- |
| Scene | Switchyard with a blockout selected | Snap and grid controls use highlighted states and compact icons in the narrower dock. The Blockout menu keeps its label. |
| Game | MainMenu in Play, Pause, Resume and Stop | Playback actions have distinct shapes, text and colors. A map opened without its game camera can still have an empty preview. |
| Hierarchy | Arena and menu entity trees | The 15 px tree text fits more rows with less vertical padding. The scene caption uses a smaller secondary style. |
| Inspector | Floor transform, texture, controller and match properties | Section headings take less height. Narrow property labels retain hover text. |
| Environment | Surface wetness, lighting scenarios and base lighting | Secondary descriptions wrap in the right dock. Sliders remain aligned with their labels. |
| Profiler | CPU summary and toolbar toggle | Clicking FPS toggles the panel. Hovering shows the entity count and update, rendering and presentation times. |
| Assets | Folder navigation and texture search | The clear icon gives the search field more width. Long asset names can still wrap onto a short second line. |
| Scripts | Project tree and opening a C++ header | File names use the interface font. Opening the file switches to the source editor. |
| Script Editor | Syntax-highlighted C++ and line numbers | Source uses a monospaced font with independent zoom. Light mode has darker syntax colors. |
| Console | Search, severity filtering and shallow bottom dock | Filters groups severity, auto-scroll and duplicate handling. The strip leaves room for the log table. |
| Animation | Created a disposable clip and inspected its timeline | Transport icons save room for the time field. Clip and keyframe controls can move to another row. |
| Animator | Two-state test controller | The graph fits on first open. The sidebar scales with the dock. Zoom out far enough and the node shows fewer detail lines. |
| Shader Graph | Ice material graph and blackboard | Asset name, Rebuild and Fit Graph share a row. Hover the name for its path and the help marker for gestures. |
| Project Settings | Project fields and editor options | Shared property sizing and secondary text improve readability. Existing font and scale controls remain available. |
| Input Actions | Gameplay map and Jump binding | The map name now sits above its field. Scheme and search have their own row. |
| Sprite Editor | Opened the circle texture and checked region controls | The initial window size is bounded by the desktop work area. |
| Release Build | Desktop target and output settings | The dialog fits within the available work area. No release was built as part of the review. |

## Remaining checks

Test fractional display scaling and multiple monitors on physical hardware. Check the headset and simulated VR views separately. On very narrow docks, the mesh editing toolbar still uses horizontal scrolling to keep all operations accessible.
