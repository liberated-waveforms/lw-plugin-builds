# Liberated Waveforms plugins

Source of the plugins on [liberatedwaveforms.download](https://liberatedwaveforms.download).

| Folder | Plugins |
| --- | --- |
| `Que_Series` | QueMorph, QueCepstral, QueFractal, Fractal Grain |
| `Mycelia_Drums` | Mycelia |
| `PDC_Sync_FX` | PDC Sync |

## Build

Needs CMake, a C++ compiler and JUCE 8.0.15.

```
git clone --depth 1 --branch 8.0.15 https://github.com/juce-framework/JUCE.git DelayLama_Port/third_party/JUCE
cmake -S Que_Series -B work/Que_Series -DCMAKE_BUILD_TYPE=Release
cmake --build work/Que_Series --config Release
```

`.github/workflows/build.yml` builds the VST3s for Windows and Linux, and lists the packages Linux needs.

## Licence

GNU Affero General Public License v3, see `LICENSE`. JUCE is used under the same licence.
Bebas Neue, JetBrains Mono and Noto Sans Egyptian Hieroglyphs are under the SIL Open Font License.
