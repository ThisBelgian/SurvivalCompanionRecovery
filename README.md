# Survival Companion Recovery

F4SE plugin for Fallout 4 (AE 1.11.x, NG and OG builds). On Survival difficulty, companions in bleedout get back up after combat by themselves, like on the lower difficulties. No stimpak is needed, and they are no longer sent home when you walk away from them.

## How it works

Survival's companion rule lives in Papyrus, in `Hardcore:HC_ManagerScript`. While the global `HC_Rule_CompanionNoHeal` is 1, the script calls `SetNoBleedoutRecovery(true)` on every companion, and when one goes down it marks them as needing healing and dismisses them once you get too far away.

This plugin does not touch the script. It keeps `HC_Rule_CompanionNoHeal` at 0, which the script already treats as "companions heal normally", and clears the leftover flags on your current companions from older saves. Because no script or record is replaced, it works next to Unlimited Survival Mode and other Survival mods.

Mods that ship their own edited `HC_ManagerScript` with a separate toggle (such as SCM) use their own setting instead; use that mod's option there.

## Settings

`SurvivalCompanionRecovery.ini`:

* `bEnabled`: 1 = companions recover on Survival, 0 = vanilla
* `bWatchCompanions`: 1 = every second on Survival, make sure the current companions can recover

## Credits

* **ThisBelgian**
* **ByteSix**: testing
