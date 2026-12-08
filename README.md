<img src="docs/banniere.png" alt="Fracas: audio-reactive visuals for OBS" width="100%">

# Fracas

Audio-reactive visuals for OBS, made for DJ sets. You put a filter on your scene, you pick your audio source, and the effects hit with the music. It runs live, inside OBS.

**[⬇ Download Fracas](https://github.com/flrnce-me/fracas-obs/releases/latest)**: free, for Windows, macOS and Linux.

<p>
  <img src="docs/captures/fil-fissures.jpg" alt="The wire and cracks over a burning forest" width="100%">
</p>
<p>
  <img src="docs/captures/cercle.jpg" alt="The screaming circle" width="49%">
  <img src="docs/captures/eclairs-rayons.jpg" alt="Lightning and rays" width="49%">
  <img src="docs/captures/fil.jpg" alt="The wire" width="49%">
  <img src="docs/captures/fissures.jpg" alt="Cracks and embers" width="49%">
</p>

*The effects are on top of the visuals from one of my sets. Those backgrounds, the little star and the faint seal in the first image don't come with Fracas.*

[Version française](README.fr.md)

⚠️ **Flash warning.** Some effects flash and move fast. If you stream to an audience, keep in mind that this can be a problem for people with photosensitive epilepsy.

## What's in it

**Shapes**

- **Wire**: a torn oscilloscope. You can turn the tearing off if you want it whole.
- **Cable**: a braided wire, the bass twists it.
- **Scanner**: a wire along the edges of the screen. Pick which edges.
- **Screaming circle**: the sound wave wrapped into a circle.
- **LED bars**: level meters on the sides, lighting up from the center, the top or the bottom.
- **Embers**: wind, gusts, a fire that slowly builds up.
- **Lightning**: bolts that come in from the edges.
- **Rays**: fired from the center on the kicks.
- **Cracks**: the glass breaks on drops.

**Image effects**

- **Burn**: trails.
- **Datamosh**: the image smears into itself.
- **Impacts**: sharp zooms and tears.
- **Corruption**: glitch bands.

Don't turn everything on at once. It looks like shit and nobody can see your scene anymore. Two or three effects at a time work a lot better, and you can change them between tracks.

## Install

Grab the download for your system on [the Releases page](https://github.com/flrnce-me/fracas-obs/releases/latest).

- **Windows**: close OBS, then run `fracas-obs-…-windows-x64-installer.exe`. It puts everything in the right place and uninstalls from "Installed apps".
    Windows shows "Windows protected your PC"? That's expected, it isn't signed (a certificate is expensive, and Fracas is free). Click "More info", then "Run anyway". If you want to check your download, its SHA-256 hash is written on the release page.
- **macOS** (Apple Silicon and Intel): close OBS, then open `fracas-obs-…-macos-universal.pkg`. You need **OBS 33 or newer**: on macOS 27, OBS 32 crashes on its own, with or without Fracas.
    macOS says Apple can't check it for malware? That's expected too, it isn't signed. Click "Done", then go to System Settings > Privacy & Security, scroll down and click "Open Anyway".
- **Ubuntu, Debian, Mint**: install the `.deb` package.
- **Any other Linux** (Arch, CachyOS, Fedora, openSUSE...): take the `linux-x86_64.tar.gz` archive and copy the `fracas-obs` folder inside it to `~/.config/obs-studio/plugins/`. Step-by-step instructions are in the archive, in English and French. You need OBS 32 or newer.

Flatpak OBS (from Flathub) isn't supported in this version: it can't see the plugin.

Then restart OBS.

Fracas is tested with OBS 33 on Windows, CachyOS and an M1 MacBook. Older OBS versions haven't been tested yet: if something breaks, tell me in the Issues.

## How to use it

1. Right-click your scene or source, then **Filters**.
2. Add the **Fracas** effect filter.
3. In **Audio source**, pick the sound the effects should react to: your DJ software, desktop audio, a mic...
4. Pick a **Preset** for your genre, then tweak whatever you want. Presets don't lock anything.
5. Like what you've got? Give your settings a name and save them as a **profile**. It shows up in the preset menu, for all your filters. The menu never resets anything on its own: to reapply the same preset after tweaking, switch back to "custom" first.

## The settings that matter

The box turns an effect on, the arrow next to it unfolds its settings.

- **Intensity**, on every effect: makes that effect stronger or weaker without touching the others.
- **Frequency**, on lightning, rays and cracks: how often they fire. Lightning has a hard limit, never more than one bolt every 0.7 seconds.
- **Nervousness**: 0 is wide and soft, good for house. 10 is thin and sharp on every kick, good for hardcore.
- **Image dimming** and **Light haze**: lower them if your image or avatar gets lost behind the effects.
- **Also react to snares**: tick this for bass music. The bass often covers the kick, so the effects barely react without it.
- **Color from the image**: the shapes take the color of the light in your image. Or untick it and choose your own.
- **Audio offset**: if the effects hit before you hear the sound, raise this.

There's also a **drop now** hotkey in Settings > Hotkeys, listed under the source that has the filter. Handy when you know a drop is coming and want it dead on.

## Good to know

- **Several scenes**: to change effects during a set, make one scene per look, each with its own filter. Keep your audio source in every scene, or use a global audio device from OBS. Otherwise the analysis stops when the scene with the sound isn't showing.
- **Quiet audio is fine**: if your source comes in low, the analysis brings it back up on its own. This only affects what the effects hear, not what goes out on your stream.
- **Flashes**: lightning and rays together never fire more than three times per second.
- **Linux, NVIDIA card, Wayland**: if OBS closes when you open a fullscreen projector, that's not Fracas, it's a known driver issue. Start OBS with `__NV_DISABLE_EXPLICIT_SYNC=1 obs`.
- **Performance**: around 1 ms per frame with every effect on, measured at 60 fps on an RTX 3060. On an M1 MacBook it runs fine in 1080p at 60 fps. Your numbers will vary: if frames start dropping, turn off an effect or two.

## What this version doesn't do

It doesn't pick effects for you during the set: you turn them on yourself, or you switch scenes. No logo or symbols yet either.

## Build it yourself

It's built on the official OBS plugin template, so you need CMake, Qt 6, the OBS development files and the usual build tools for your system.

```bash
cmake --preset ubuntu-x86_64
cmake --build --preset ubuntu-x86_64
```

The preset is called `ubuntu`, but it works on CachyOS too. The plugin ends up in `build_x86_64/rundir/RelWithDebInfo/`. On Windows, use the `windows-x64` preset with Visual Studio 2022. On macOS, use the `macos` preset with Xcode.

## License

GPL-2.0-or-later, see [LICENSE](LICENSE). Made by [FLRNCE](https://flrnce.me/).
