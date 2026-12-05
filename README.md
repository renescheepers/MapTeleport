# Map Teleport

![Map Teleport Logo](logo.png)

Available on the Satisfactory Mod Repository: **[ficsit.app/mod/MapTeleport](https://ficsit.app/mod/MapTeleport)** (installable via Satisfactory Mod Manager).

A simple mod that lets you open the map (M) and Shift + Left-Click anywhere you've already explored to teleport there.

## What it does

- Only lets you teleport to areas you've actually uncovered on the map. Black fog-of-war spots are blocked, and teleporting won't reveal extra fog of war around where you land.
- Waits until the terrain and collision finish loading before dropping you down, so you don't fall through the map or take fall damage.
- If there's no safe place to stand where you clicked (water, steep cliff, stuck inside a building), it puts you back where you started.
- After teleporting, a **Back** button appears in the map footer so you can jump back to your previous spot (and toggle back and forth).
- You have to be on foot (get out of vehicles and hypertubes first).

If you run into any bugs or broken landing spots, report them on [GitHub](https://github.com/renescheepers/MapTeleport/issues).

## Building on Windows (Win64 + LinuxServer)

Prerequisites on your Windows build PC:

1. [Satisfactory Modding Unreal Engine (CSS-UE5)](https://docs.ficsit.app/satisfactory-modding/latest/Development/BeginnersGuide/dependencies.html) + Visual Studio 2022 (C++ desktop workload).
2. UE5 Linux Cross-Compile Toolchain (for `LinuxServer` dedicated server builds).
3. Cloned [SatisfactoryModLoader](https://github.com/satisfactorymodding/SatisfactoryModLoader) starter project.

Build from PowerShell:

```powershell
.\scripts\build-windows.ps1 `
  -SmlProjectDir "C:\Dev\SatisfactoryModLoader" `
  -UnrealEngineDir "C:\Dev\UnrealEngine-CSS"
```

Or copy this folder into `<SatisfactoryModLoader>\Mods\MapTeleport`, open `FactoryGame.uproject`, and package with **Alpakit** (selecting both `Windows` and `LinuxServer`).
