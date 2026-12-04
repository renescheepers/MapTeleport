# Map Teleport

Available on the Satisfactory Mod Repository: **[ficsit.app/mod/MapTeleport](https://ficsit.app/mod/MapTeleport)** (installable via Satisfactory Mod Manager).

A pure C++ + Slate Satisfactory mod (SML `^3.12.1`) that lets you **Ctrl + Left-Click** any explored location on the in-game map to safely teleport there in singleplayer, listen-server multiplayer, and dedicated servers.

## Features

- **Ctrl + Left-Click on the map:** Click any explored point at any zoom level or pan offset without interfering with panning, markers, stamps, or pings.
- **On-map hint & status bar:** Displays a compact hint in the bottom-left map footer while the map is open and shows live feedback when an area is unexplored, blocked, or loading.
- **Explored-only enforcement:** Checks Satisfactory's shared Fog of War grid (`AFGMapManager::GetFogOfWarRawData`) against the terrain heightmap (`HeightData_Test`) on both client (instant feedback) and server (authoritative), while suppressing Fog of War reveal during teleport holds so teleporting never explores extra fog.
- **Safe landing & anti-fall-through:**
  - Holds the player in `MOVE_Flying` above the destination until both server and client finish World Partition streaming (`IsLevelStreamingComplete`) and local Chaos collision is registered.
  - Traces downward from sky height using the player's exact capsule collision channels, rejecting steep slopes (>45°), deep water, and intersecting objects/buildings.
  - Searches concentric rings up to 30 m if the clicked spot is obstructed, and rolls back to the player's origin if no safe spot exists.
  - Suppresses fall damage and watches for void fall-through for 3 seconds after landing.
- **Multiplayer & dedicated server ready:** Uses a server-authoritative `UFGRemoteCallObject` with per-player job tracking. All Slate/UMG code is guarded with `#if !UE_SERVER` for clean `LinuxServer` builds.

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
