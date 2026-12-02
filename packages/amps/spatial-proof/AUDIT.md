# Game-library spatial-audio audit — 2026-09-20

This is an evidence ledger, not a compatibility whitelist. The inventory contains 84 cached Steam entries and six additional named games. Thirty Steam entries have local Linux manifests; 54 were not scanned locally. A cache entry does not prove ownership, installation completeness, or the current Windows build.

The read-only scan covered 2,361 PE files. Twelve titles contain a Windows spatial interface identifier; those can come from bundled, unused middleware. Absence is equally inconclusive. No real game in this audit has yet been observed submitting dynamic objects.

## Measured result

Cyberpunk 2077, local Steam build 20383525, activated the patched Windows spatial API during a bounded startup run. It queried the 16-object capacity, then requested **zero dynamic objects** and a **7.1.4 bed** (`StaticObjectTypeMask=0x1ffe`). It activated 12 static objects and performed 4,968 update passes. No `SetPosition` calls occurred. The invocation included `-benchmark`, but gameplay and benchmark completion were not verified; this result must not be generalized to every scene or version.

This is stronger evidence than the [CDPR Atmos setup page](https://support.cdprojektred.com/en/cyberpunk/pc/gameplay/issue/1877/what-is-dolby-atmos-and-how-to-enable-it), which establishes a Windows system-spatial setup but does not specify dynamic versus static output. See [trace summary](cyberpunk-trace.json).

## How to interpret the classifications

- **Observed system static bed:** real Windows API calls observed; no dynamic export in that trace.
- **Documented system spatial / spatial formats / spatial option:** primary source describes Windows Sonic, a system setting or 3D option. Objects still require tracing.
- **Game binaural / game spatial rendering:** the documented mode is rendered inside the game. Avoid applying another headphone HRTF to that output.
- **Binary candidate:** an interface identifier is present in local binaries; it may never be called.
- **Marketing / technical discussion:** insufficient to establish this PC build or its output contract.
- **Unverified:** no affirmative evidence established here. This does **not** mean unsupported.

[Microsoft describes](https://learn.microsoft.com/en-us/windows/win32/coreaudio/spatial-sound) both static channel beds and dynamic sources within the same platform API. [Wwise maps](https://www.audiokinetic.com/en/library/edge/?id=windows_specificinfo.html&source=SDK) System Audio Objects to Windows dynamic objects, but authoring ordinary 3D voices in Wwise does not establish that a game exports those objects.

## Full Steam inventory

“PE hit” is binary screening only; “local” means a manifest exists. Source-specific evidence, build IDs and matched file paths are in [the machine-readable ledger](library-audit.json).

| Entry                                                                                                                                           | Local | PE hit      | Evidence class               |
| ----------------------------------------------------------------------------------------------------------------------------------------------- | ----- | ----------- | ---------------------------- |
| 7 Days to Die                                                                                                                                   | no    | not scanned | unverified                   |
| Aimlabs                                                                                                                                         | yes   | none found  | unverified                   |
| Aircar                                                                                                                                          | no    | not scanned | unverified                   |
| Alan Wake                                                                                                                                       | yes   | none found  | unverified                   |
| Alan Wake's American Nightmare                                                                                                                  | no    | not scanned | unverified                   |
| Among Us                                                                                                                                        | no    | not scanned | unverified                   |
| Among Us 3D: VR                                                                                                                                 | no    | not scanned | unverified                   |
| Apex Legends                                                                                                                                    | no    | not scanned | unverified                   |
| ARC Raiders                                                                                                                                     | yes   | none found  | unverified                   |
| Arizona Sunshine® VR Legacy                                                                                                                     | no    | not scanned | unverified                   |
| ARK: Survival Ascended                                                                                                                          | yes   | none found  | unverified                   |
| ARK: Survival Evolved                                                                                                                           | no    | not scanned | unverified                   |
| [Baldur's Gate 3](https://www.audiokinetic.com/en/learn/videos/llaruot15kc/?course=wwise251&lesson=4)                                           | yes   | none found  | technical discussion         |
| Beat Saber                                                                                                                                      | yes   | none found  | unverified                   |
| Bigscreen Beta                                                                                                                                  | no    | not scanned | unverified                   |
| Blade & Sorcery                                                                                                                                 | yes   | none found  | unverified                   |
| BONELAB                                                                                                                                         | no    | not scanned | unverified                   |
| BONEWORKS                                                                                                                                       | no    | not scanned | unverified                   |
| Braid                                                                                                                                           | no    | not scanned | unverified                   |
| Call of Duty®                                                                                                                                   | no    | not scanned | unverified                   |
| Contractors VR                                                                                                                                  | no    | not scanned | unverified                   |
| Control Ultimate Edition                                                                                                                        | yes   | yes         | binary candidate             |
| Counter-Strike                                                                                                                                  | no    | not scanned | unverified                   |
| [Counter-Strike 2](https://www.counter-strike.net/cs2)                                                                                          | no    | not scanned | game spatial rendering       |
| Counter-Strike: Condition Zero                                                                                                                  | no    | not scanned | unverified                   |
| [Counter-Strike: Source](https://blog.counter-strike.net/2012/08/3805/)                                                                         | no    | not scanned | documented channel rendering |
| [Cyberpunk 2077](https://support.cdprojektred.com/en/cyberpunk/pc/gameplay/issue/1877/what-is-dolby-atmos-and-how-to-enable-it)                 | yes   | yes         | observed system static bed   |
| Dark Horizons: Mechanized Corps (Classic)                                                                                                       | no    | not scanned | unverified                   |
| Day of Defeat                                                                                                                                   | no    | not scanned | unverified                   |
| DayZ                                                                                                                                            | no    | not scanned | unverified                   |
| [Dead Space](https://www.ea.com/able/resources/dead-space/dead-space/pc/audio)                                                                  | no    | not scanned | documented spatial option    |
| [DOOM: The Dark Ages](https://gear.bethesda.net/products/doom-the-dark-ages-collectors-bundle)                                                  | no    | not scanned | marketing only               |
| ELDEN RING                                                                                                                                      | no    | not scanned | unverified                   |
| Factorio                                                                                                                                        | yes   | none found  | unverified                   |
| Fallout 4 VR                                                                                                                                    | no    | not scanned | unverified                   |
| Fallout: New Vegas                                                                                                                              | no    | not scanned | unverified                   |
| FORTIFY                                                                                                                                         | no    | not scanned | unverified                   |
| Green Hell                                                                                                                                      | no    | not scanned | unverified                   |
| Guild Wars 2®                                                                                                                                   | no    | not scanned | unverified                   |
| [Half-Life: Alyx](https://steamcommunity.com/app/596420/announcements/)                                                                         | yes   | none found  | game spatial rendering       |
| [Halo Infinite](https://www.halowaypoint.com/news/inside-infinite-march-2021)                                                                   | yes   | yes         | documented spatial formats   |
| Halo: Campaign Evolved                                                                                                                          | yes   | yes         | binary candidate             |
| Halo: The Master Chief Collection                                                                                                               | yes   | yes         | binary candidate             |
| Hardspace: Shipbreaker                                                                                                                          | no    | not scanned | unverified                   |
| [Hogwarts Legacy](https://portkeygamessupport.wbgames.com/hc/en-us/articles/13674813438355-Hogwarts-Legacy-PC-Features-FAQ)                     | yes   | yes         | documented system spatial    |
| Horizon Zero Dawn™ Complete Edition                                                                                                             | yes   | none found  | unverified                   |
| MECCHA CHAMELEON                                                                                                                                | no    | not scanned | unverified                   |
| Midnight Moments                                                                                                                                | yes   | none found  | unverified                   |
| No Man's Sky                                                                                                                                    | yes   | yes         | binary candidate             |
| Old School RuneScape                                                                                                                            | no    | not scanned | unverified                   |
| Palworld                                                                                                                                        | no    | not scanned | unverified                   |
| PEAK                                                                                                                                            | no    | not scanned | unverified                   |
| Phasmophobia                                                                                                                                    | yes   | none found  | unverified                   |
| POPULATION: ONE                                                                                                                                 | no    | not scanned | unverified                   |
| Portal                                                                                                                                          | no    | not scanned | unverified                   |
| Portal 2                                                                                                                                        | no    | not scanned | unverified                   |
| Portal Reloaded                                                                                                                                 | no    | not scanned | unverified                   |
| Portal with RTX                                                                                                                                 | no    | not scanned | unverified                   |
| PowerWash Simulator 2                                                                                                                           | yes   | yes         | binary candidate             |
| Project Zomboid                                                                                                                                 | no    | not scanned | unverified                   |
| [PUBG: BATTLEGROUNDS](https://store.steampowered.com/news/posts/?appids=578080%2C1046180&enddate=1527141761&feed=steam_community_announcements) | no    | not scanned | game binaural option         |
| R.E.P.O.                                                                                                                                        | no    | not scanned | unverified                   |
| Resonite                                                                                                                                        | no    | not scanned | unverified                   |
| RetroArch                                                                                                                                       | no    | not scanned | unverified                   |
| Rust                                                                                                                                            | no    | not scanned | unverified                   |
| Satisfactory                                                                                                                                    | yes   | yes         | binary candidate             |
| [Sea of Thieves](https://www.seaofthieves.com/release-notes/2.4.1)                                                                              | no    | not scanned | documented system spatial    |
| shapez 2 - Factory                                                                                                                              | yes   | none found  | unverified                   |
| Space Engineers                                                                                                                                 | no    | not scanned | unverified                   |
| [Split Fiction](https://www.xbox.com/en-US/games/store/split-fiction/9P6RK94HJPZM)                                                              | no    | not scanned | marketing only               |
| Star Trek Online                                                                                                                                | no    | not scanned | unverified                   |
| [STAR WARS Jedi: Fallen Order™](https://www.dolby.com/en-gb/experience/star-wars-jedi-fallen-order/)                                            | yes   | none found  | marketing only               |
| [STAR WARS Jedi: Survivor™](https://www.dolby.com/en-gb/experience/star-wars-jedi-survivor/)                                                    | yes   | yes         | binary candidate             |
| STAR WARS™ Knights of the Old Republic™                                                                                                         | no    | not scanned | unverified                   |
| STAR WARS™ Knights of the Old Republic™ II: The Sith Lords™                                                                                     | no    | not scanned | unverified                   |
| [STAR WARS™: Squadrons](https://www.ea.com/able/resources/star-wars/star-wars-squadrons/pc/audio-settings)                                      | yes   | yes         | game binaural option         |
| Stray                                                                                                                                           | no    | not scanned | unverified                   |
| Terraria                                                                                                                                        | yes   | none found  | unverified                   |
| Undertale                                                                                                                                       | no    | not scanned | unverified                   |
| Universe Sandbox                                                                                                                                | no    | not scanned | unverified                   |
| Valheim                                                                                                                                         | yes   | none found  | unverified                   |
| Vegas Infinite by PokerStars                                                                                                                    | yes   | yes         | binary candidate             |
| [VRChat](https://ask.vrchat.com/t/developer-update-4-december-2025/47243)                                                                       | yes   | none found  | game spatial rendering       |
| Walkabout Mini Golf                                                                                                                             | yes   | none found  | unverified                   |

## Additional games and version boundaries

- **[Overwatch](https://www.youtube.com/watch?v=Acxz3N8FRUo):** 2016 developer video demonstrates built-in Dolby Atmos for Headphones. Current Overwatch build not verified; do not assume external objects or layer HRTF.
- **[Diablo IV](https://www.dolby.com/en-in/experience/diablo-iv/):** Dolby product listing and speaker layout choices do not establish PC dynamic objects.
- **[Fortnite](https://store.epicgames.com/news/fortnite-on-pc-best-settings-for-competitive-play-in-2026):** Epic PC 2026 guide describes built-in 3D Headphones binaural path. Actual local version/settings not verified.
- **World of Warcraft:** No affirmative primary-source or runtime evidence of external Windows dynamic objects in this audit.
- **Hearthstone:** No affirmative primary-source or runtime evidence of external Windows dynamic objects in this audit.
- **Heroes of the Storm:** No affirmative primary-source or runtime evidence of external Windows dynamic objects in this audit.

Call of Duty HQ does not identify which individual titles are owned or installed. [BO6’s developer notes](https://www.callofduty.com/patchnotes/2024/10/bo6-preseason-patch-notes) document its internal Universal HRTF mode; this is not a claim about every HQ title.

## Next trace candidates

Hogwarts has the clearest [PC-specific Windows Sonic documentation](https://portkeygamessupport.wbgames.com/hc/en-us/articles/13674813438355-Hogwarts-Legacy-PC-Features-FAQ) and both client/stream identifiers in the local executable and Wwise DLL. Halo Infinite has [developer documentation](https://www.halowaypoint.com/news/inside-infinite-march-2021) naming Sonic, Atmos and DTS plus both identifiers. Jedi Survivor is a secondary candidate based on binary evidence; its Dolby listing alone is insufficient.

Keep Squadrons’ documented Binaural option distinct even though its executable contains a spatial client identifier. Do not infer that all VR games use the same rendering path. Neither market share nor growth/decline of Windows dynamic-object adoption was measured by this inventory.
