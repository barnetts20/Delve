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

To try a shot, place a **Delve Shot Test** actor in a level, select it, and press **Fire** in the Details panel. Shots only animate while the viewport is set to Realtime.

To run the rules tests, open **Tools > Session Frontend > Automation** and run `Delve.Rules`.

## Command line

Needs CMake 3.20 or newer and a C++20 compiler.

```
cmake -S Runner -B Runner/build
cmake --build Runner/build --config Release
```

Units, their actions and the test fight are in `Data/units.json`. Accuracy is in `Data/aim.json`. Change a number and run again; nothing needs rebuilding.

The program is `Runner/build/delve`, or `Runner\build\Release\delve.exe` with Visual Studio.

| Command | What it does |
| --- | --- |
| `delve test` | Runs the rules tests |
| `delve hit-report` | Hit chance by Perception, distance and cover, as CSV |
| `delve fight [seed]` | Plays one automated fight and prints what happens |
| `delve fights [count] [party] [enemies]` | Plays many automated fights and prints averages. Each side is a list such as `defender,specialist,elementalist,doctor` |
| `delve speed` | Shots resolved per second |
