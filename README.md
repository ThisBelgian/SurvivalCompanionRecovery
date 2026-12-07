# Survival Companion Recovery

F4SE plugin for Fallout 4 (AE 1.11.x, NG and OG builds). On Survival difficulty, companions in bleedout get back up after combat by themselves, like on the lower difficulties. No stimpak is needed, and they are no longer sent home when you walk away from them.

## How it works

Survival's companion rule lives in Papyrus, in `Hardcore:HC_ManagerScript`. While the global `HC_Rule_CompanionNoHeal` is 1, the script calls `SetNoBleedoutRecovery(true)` on every companion, and when one goes down it marks them as needing healing and dismisses them once you get too far away.

This plugin does not touch the script. It keeps `HC_Rule_CompanionNoHeal` at 0, which the script already treats as "companions heal normally", and clears the leftover flags on your current companions from older saves. Because no script or record is replaced, it works next to Unlimited Survival Mode and other Survival mods.

Mods that ship their own edited `HC_ManagerScript` with a separate toggle (such as SCM) use their own setting instead; use that mod's option there.

## Performance

No hooks, nothing runs per frame. Once a game is loaded, one small check runs on the main thread every second: one number compare, plus two flag reads per companion while on Survival. It only writes anything when something actually needs fixing.

## Uninstalling

The global is saved in your save file as 0. After removing the plugin, companions keep recovering until Survival is switched on again: set the difficulty to something else and back to Survival to restore vanilla behaviour.

## Settings

`SurvivalCompanionRecovery.ini`:

* `bEnabled`: 1 = companions recover on Survival, 0 = vanilla
* `bWatchCompanions`: 1 = every second on Survival, make sure the current companions can recover
* `bRobotsOnly`: 1 = only robot companions (anything with the `ActorTypeRobot` keyword: Codsworth, Curie in her robot body, Ada, Automatron and modded robots) get back up. Humanoid companions and Dogmeat keep Survival's rule and need a stimpak. In this mode Survival's own rule stays on, and the plugin only lets robots off. If a robot is still down when you walk far away, Survival can still send it home; once it is back up, walking away is safe.

## Credits

* **ThisBelgian**
* **ByteSix**: testing
