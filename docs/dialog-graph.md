# Dialog Graph

Open **Windows → Dialog Graph**. For a new graph enter a new path inside an existing assets directory, click **+ Node** and edit the speaker and line. Set a start node and connect choices with the Target menu. Drag nodes to arrange them. Middle-drag to pan. Gold connections are conditional. **Play from start** runs a snapshot with fresh facts. Save validates before replacing a file. Selecting a .dialoggraph in Assets opens it. Existing linear .dialog documents still use DialogDocument and DialogPlayback.

```yaml
start: gate
nodes:
  gate:
    speaker: Pip
    text: "Who rang the bell?"
    x: 20
    y: 60
    choices:
      - {label: "I heard it too.", target: ford, require: heard, grant: frost, event: learn_frost}
      - {label: "Goodbye.", target: leave}
  ford: {speaker: Pip, text: "Take this seed.", x: 310, y: 20}
  leave: {speaker: Pip, text: "Until next time.", x: 310, y: 180}
```

Node IDs are map keys. A node without choices ends after its line. Each other node must have an unconditional path to an ending. Validation rejects duplicate IDs, disconnected nodes, missing targets, contradictory flags and trapped cycles. Coordinates are editor-only. Each reply can require one fact, exclude one fact, grant one fact and emit one named event. The game decides what each event means. No scripts are executed from the file.

Include `Canis/DialogGraph.hpp`. Start a DialogSession with `session.Start(DialogGraph::Load(path), facts)`. Call Tick with frame seconds. While active, show Node().speaker and VisibleText(). Continue reveals text first and later dismisses an ending. Choices returns visible replies in source order after reveal. Choose takes a zero-based visible index, grants its fact, enters the target and returns an event string. Guard Node() with !Finished(). Copy Flags() into the game save to retain facts between conversations. A session owns its graph so editing the asset cannot invalidate active playback.
