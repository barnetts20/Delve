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

### Play a run

1. Make a new **Basic** level and drag a **Delve Fight** actor into it, at 0, 0, 0.
2. Press **Play**. It takes over the camera and the mouse. Win a fight and press N for the next one: wounds and spent cards carry over, and every tenth win restores both. After each win you can also take one of three generated cards; it replaces the weakest card in that character's deck. As long as a character has unspent found cards, one of them is in the opening hand. **Found Cards Back Every** in the Details panel lets spent ones return before the restoration.

| Input | What it does |
| --- | --- |
| Click the floor | Move. Hold and drag to choose where to look; otherwise the unit faces the nearest enemy |
| 1-9, or click an action or card | Choose it, then click a target. The numbers next to the mouse are the chances. Hover over a card to see what it needs and which of its parts are asleep |
| Right click | Put the action away |
| F and click | Turn on the spot, which costs movement |
| Enter | End the turn |
| 1-3 after a win, or click | Take one of the found cards |
| P | Let the AI play the rest of this turn |
| Space | Speed up playback while held |
| WASD, Q and E, wheel | Pan, turn and zoom the camera |
| Shift with N, G or R | New run, other enemies, or the same run again. No Shift needed after a loss |
| H | Hide or show the help |

The party, enemy group, seed, playback speed, brightness and lighting are in the Details panel. `Data/units.json`, `Data/cards.json` and `Data/card-generator.json` are read again for every run, so changed numbers count from the next one.

The playable fight writes three files to `Saved/Delve` for tuning: `run-rounds.csv` (round times), `cards-played.csv` (every card you played and what it did) and `found-cards.txt` (the found cards you took and left). Turn found cards off with **Find Cards** in the Details panel.

The time each round takes is added to `Saved/Delve/run-rounds.csv`, split into choosing and playback.

### Try one shot

To try a shot, place a **Delve Shot Test** actor in a level, select it, and press **Fire** in the Details panel. Shots only animate while the viewport is set to Realtime.

To run the rules tests, open **Tools > Session Frontend > Automation** and run `Delve.Rules`.

## Command line

Needs CMake 3.20 or newer and a C++20 compiler.

```
cmake -S Runner -B Runner/build
cmake --build Runner/build --config Release
```

Cards and starter decks are in `Data/cards.json`. A card can need gear (an item's id, proficiency or tag), a class or a subclass, or nothing. A stat can only be needed by one part of a card, so a low stat never makes the whole card useless.

The card generator's bases, modifiers and prices are in `Data/card-generator.json`. A card's price is in points, where 10 is one basic attack, 25 a starter card and 90 the strongest find. `delve generator` shows which prices are off.

Items, classes, units and enemy groups are in `Data/units.json`. A unit gets its class's reaction, proficiencies and slots, then adds its own. Accuracy is in `Data/aim.json`. Change a number and run again; nothing needs rebuilding.

The program is `Runner/build/delve`, or `Runner\build\Release\delve.exe` with Visual Studio.

| Command | What it does |
| --- | --- |
| `delve test` | Runs the rules tests |
| `delve hit-report` | Hit chance by Perception, distance and cover, as CSV |
| `delve fight [seed] [party] [enemies] [cards]` | Plays one automated fight and prints what happens. End with the word `cards` to give everyone their starter deck |
| `delve fights [count] [party] [enemies]` | Plays many automated fights and prints averages. Each side is a list such as `defender,specialist,elementalist,doctor` |
| `delve cards [count] [cards]` | What each starter card adds to how far the party gets, in a deck of nothing else |
| `delve card-worth [situations]` | What one play of each starter card is worth, where a basic attack is 10. Trust it most for damage |
| `delve generate [count] [power] [seed]` | Prints generated cards |
| `delve check-generator [count]` | Generates many cards and checks that every one follows the rules |
| `delve generator [count] [situations] [power]` | Measures generated cards and shows where the prices are off |
| `delve review-data [file] [situations] [generated]` | Writes all starter decks and some generated cards as JSON, for the card review page |
| `delve delves [count] [party] [cards]` | How many fights in a row a party wins while enemies get stronger. Wounds carry over, with a full restoration every 10 fights. End with `cards` for starter decks, or `generated60` for decks of generated cards with that power. `DELVE_CARDS_PER_WIN=1` adds found cards, and `DELVE_FOUND_BACK_EVERY=5` lets spent ones return after that many wins |
| `delve roster [count]` | The same for every subclass, each in the slot it is meant for |
| `delve milestones [count] [subclasses] [milestones] [small]` | What each milestone in `Data/milestones.json` adds to how far the party gets. `small` uses three stronger enemies instead of five |
| `delve types [count]` | Damage per round with each damage type against each enemy group |
| `delve speed` | Shots resolved per second |
