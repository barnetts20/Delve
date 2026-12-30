# Delve

A turn-based sci-fi/fantasy deckbuilding roguelike in Unreal Engine 5.7.

The rules live in a core that runs with or without Unreal, so fights can be tested in bulk from the command line.

| Folder | Contents |
| --- | --- |
| `Source/DelveCore` | The rules: standard C++20, no engine calls |
| `Source/Delve` | The Unreal game module |
| `Runner` | Command-line program that runs the core |
| `Data` | JSON content and tuning, read by both |

## Unreal

1. Right-click `Delve.uproject` and choose **Generate Visual Studio project files**.
2. Open `Delve.sln`, build **Development Editor** for Win64, and run.

### Play a fight

1. Make a new **Basic** level and drag a **Delve Fight** actor into it, at 0, 0, 0.
2. Press **Play**. The fight takes over the camera and the mouse.

| Input | What it does |
| --- | --- |
| Click the floor | Move. Hold and drag to choose where to look; otherwise the unit faces the nearest enemy |
| 1-9, or click an action | Choose an action, then click a target. The numbers next to the mouse are the chances |
| Right click | Put the action away |
| F and click | Turn on the spot, which costs movement |
| Enter | End the turn |
| P | Let the AI play the rest of this turn |
| Space | Speed up playback while held |
| WASD, Q and E, wheel | Pan, turn and zoom the camera |
| Shift with N, G or R | Next seed, next enemy group, or restart. No Shift needed after a fight |
| H | Hide or show the help |

The party, enemy group, seed, playback speed, brightness and lighting are in the Details panel. `Data/units.json` is read again for every fight, so changed numbers count from the next restart.

The time each round takes is added to `Saved/Delve/rounds.csv`, split into choosing and playback.

### Try one shot

To try a shot, place a **Delve Shot Test** actor in a level, select it, and press **Fire** in the Details panel. Shots only animate while the viewport is set to Realtime.

To run the rules tests, open **Tools > Session Frontend > Automation** and run `Delve.Rules`.

## Command line

Needs CMake 3.20 or newer and a C++20 compiler.

```
cmake -S Runner -B Runner/build
cmake --build Runner/build --config Release
```

Items, classes, units and enemy groups are in `Data/units.json`. A unit gets its class's reaction, proficiencies and slots, then adds its own. Accuracy is in `Data/aim.json`. Change a number and run again; nothing needs rebuilding.

The program is `Runner/build/delve`, or `Runner\build\Release\delve.exe` with Visual Studio.

| Command | What it does |
| --- | --- |
| `delve test` | Runs the rules tests |
| `delve hit-report` | Hit chance by Perception, distance and cover, as CSV |
| `delve fight [seed] [party] [enemies]` | Plays one automated fight and prints what happens |
| `delve fights [count] [party] [enemies]` | Plays many automated fights and prints averages. Each side is a list such as `defender,specialist,elementalist,doctor` |
| `delve delves [count] [party]` | How many fights in a row a party wins while enemies get stronger. Wounds carry over, with a full restoration every 6 fights |
| `delve roster [count]` | The same for every subclass, each in the slot it is meant for |
| `delve milestones [count] [subclasses] [milestones] [small]` | What each milestone in `Data/milestones.json` adds to how far the party gets. `small` uses three stronger enemies instead of five |
| `delve types [count]` | Damage per round with each damage type against each enemy group |
| `delve speed` | Shots resolved per second |
