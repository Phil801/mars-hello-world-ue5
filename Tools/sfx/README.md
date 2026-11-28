# Procedural weapon sound effects

`generate_sfx.py` synthesizes the original, copyright-free shot sounds (numpy only, like the music tool).

```bash
# from the repo root; needs numpy
python3 Tools/sfx/generate_sfx.py --out RawAudio/SFX --seed 801 --variations 2
```

| Output (`RawAudio/SFX/`) | Who | Sound Cue (`/Game/Audio/SFX/`) |
|---|---|---|
| `SFX_XBot_Laser_01/02.wav` | X-Bot eye laser | `SFX_XBot_Laser_Cue` |
| `SFX_Venusian_Pop_01/02.wav` | Venusian orb + pulse | `SFX_Venusian_Pop_Cue` |
| `SFX_Martian_Shloop_01/02.wav` | Martian spit | `SFX_Martian_Shloop_Cue` |
| `SFX_Astronaut_Rifle_01/02.wav` | Player rifle (.30 cal) | `SFX_Astronaut_Rifle_Cue` |

Each cue is a Random node over the two takes, SoundClass `SC_Effects`, attenuation `ATT_Default`.
After regenerating, right-click the waves in `/Game/Audio/SFX` > Reimport (their source is `RawAudio/SFX`).
Code: `Source/MarsHelloWorld/Audio/MarsSfx.h`, called from each combatant's `OnAttackFired`.
