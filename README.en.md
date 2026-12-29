# ![DiscScene](docs/banner.png)

[Español](README.md#español) · **English**

## English

**DiscScene** is a portable music visualizer for Windows x64. It detects what’s playing in AIMP, Spotify, or any player that shares track information with Windows.

DiscScene automatically looks for the front cover, back cover, and CD artwork. It downloads available images and saves them by album so you can see them again when you play another track from the same record.

Explore the 3D case, spin the CD with your mouse, and follow the lyrics as the level bars react to the music.

**[⬇️ Download DiscScene for Windows x64](https://github.com/PedroSandovalFernandez/DiscScene/releases/latest/download/DiscScene-portable-win-x64.zip)** · [View releases](https://github.com/PedroSandovalFernandez/DiscScene/releases)

![DiscScene in action. The case rotates, opens to reveal the booklet, then shows the front cover beside the CD.](docs/discscene.gif)

## 🎧 Getting started

1. Extract the ZIP to a folder where you have write access.
2. Open `DiscScene.exe`.
3. Play music in AIMP, Spotify, or another player that supports Windows media sessions.

DiscScene stores settings in `DiscScene.ini` and artwork in `Albums` next to the executable. To update, close the app and extract the new version into the same folder.

The interface defaults to Spanish. Open **Ajustes → Idioma**, choose **English**, and click **Guardar cambios**. You can switch languages later under **Settings → Language**.

## 💿 Explore the album

[View the front cover and CD in high resolution](docs/screenshots/portada.jpg)

| Angled view | Spine |
| --- | --- |
| ![Angled view of the case and CD](docs/screenshots/perspectiva.jpg) | ![Case spine and disc label](docs/screenshots/lomo.jpg) |
| **Back cover** | **Open case** |
| ![Back cover with the track list](docs/screenshots/contraportada.jpg) | ![Open case showing both covers](docs/screenshots/caja-abierta.jpg) |

- **Case** · Click to open or close it. Drag to rotate it.
- **CD** · Hold the left mouse button to stop the disc. Drag around its center to spin it by hand.
- **Views** · Move the mouse to reveal the toolbar and choose Front, Back, Spine, Open, Inside, or CD.

## Artwork and customization

DiscScene can search MusicBrainz, Cover Art Archive, and Coveralia for missing images. In **Artwork**, edit the album and artist names, compare releases, and choose images for each part of the case.

With **AIMP**, you can also use images from the song’s folder. Enable **Use images from my library** under **Settings → Artwork and library**. Use the names `cover`, `back`, `cd`, `tray`, and `booklet` with a JPG, JPEG, PNG, or BMP extension. You can also use `front` for the cover and `folder` for the CD. Saving copies next to your music is optional and preserves existing files.

Under **Settings**, you can show or hide lyrics, the CD, and level bars, change the case finish, and adjust rotation speed. **Reset settings** restores the default visual settings.

## Build from source

You need Visual Studio with C++ support, the Windows SDK, and CMake 3.24 or later. Download the official AIMP SDK 5.40 and copy the contents of `Sources\Cpp` (or `Source\Cpp`) into `sdk/`. Then run `iniciar.cmd` or build from the project root.

```
cmake -S . -B build -A x64
cmake --build build --config Release
```

The executable with embedded resources is generated at `build\bin\Release\DiscScene.exe`.

To change the case geometry, edit and run `tools/build_miau_case.py` before building.

## Credits

Permanent Marker Regular is distributed under the Apache License 2.0. See the [license](resources/fonts/LICENSE.txt) and [source](resources/fonts/SOURCE.txt).
