# ![DiscScene](docs/banner.png)

[Español](#español) · [English](#english)

## Español

**DiscScene** es un visualizador de música portátil para Windows x64. Detecta lo que escuchas en AIMP, Spotify o cualquier reproductor que comparta la información de la canción con Windows.

Busca y descarga automáticamente la portada, la contraportada y el arte del CD cuando están disponibles. Guarda las imágenes por álbum para volver a mostrarlas al escuchar cualquier canción del mismo disco.

Explora la caja en 3D, gira el CD con el ratón y sigue la letra mientras las barras de nivel reaccionan a la música.

**[⬇️ Descargar DiscScene para Windows x64](https://github.com/PedroSandovalFernandez/DiscScene/releases/latest/download/DiscScene-portable-win-x64.zip)** · [Ver versiones](https://github.com/PedroSandovalFernandez/DiscScene/releases)

## English

**DiscScene** is a portable music visualizer for Windows x64. It detects what’s playing in AIMP, Spotify, or any player that shares track information with Windows.

DiscScene automatically looks for the front cover, back cover, and CD artwork. It downloads available images and saves them by album so you can see them again when you play another track from the same record.

Explore the 3D case, spin the CD with your mouse, and follow the lyrics as the level bars react to the music.

**[⬇️ Download DiscScene for Windows x64](https://github.com/PedroSandovalFernandez/DiscScene/releases/latest/download/DiscScene-portable-win-x64.zip)** · [View releases](https://github.com/PedroSandovalFernandez/DiscScene/releases) · [Full guide in English](README.en.md) · [Español](#español)

![DiscScene en acción. La caja gira, se abre para mostrar el libreto y vuelve a la portada junto al CD.](docs/discscene.gif)

## 🎧 Primeros pasos

1. Extrae el ZIP en una carpeta donde puedas escribir.
2. Abre `DiscScene.exe`.
3. Reproduce música en AIMP, Spotify o un reproductor compatible con las sesiones de medios de Windows.

DiscScene guarda los ajustes en `DiscScene.ini` y el arte en `Albums`, junto al ejecutable. Para actualizar, cierra la app y extrae la nueva versión en esa misma carpeta.

En **Ajustes → Idioma** puedes elegir español, inglés, portugués de Brasil o francés. Pulsa **Guardar cambios** para aplicar el idioma sin reiniciar.

## 💿 Explora el álbum

[Ver la portada y el CD en alta resolución](docs/screenshots/portada.jpg)

| Vista en perspectiva | Lomo |
| --- | --- |
| ![Caja en perspectiva con el CD](docs/screenshots/perspectiva.jpg) | ![Lomo de la caja y etiqueta del disco](docs/screenshots/lomo.jpg) |
| **Contraportada** | **Caja abierta** |
| ![Contraportada con la lista de canciones](docs/screenshots/contraportada.jpg) | ![Caja abierta con la portada y la contraportada](docs/screenshots/caja-abierta.jpg) |

- **Caja** · Haz clic para abrirla o cerrarla. Arrastra para girarla.
- **CD** · Mantén pulsado el botón izquierdo para detenerlo y arrastra alrededor del centro para girarlo a mano.
- **Vistas** · Mueve el ratón para mostrar la barra de controles y elige Frente, Trasera, Lomo, Abrir, Dentro o CD.

## Arte y personalización

DiscScene puede buscar las imágenes que faltan en MusicBrainz, Cover Art Archive y Coveralia. En **Arte** puedes editar el nombre del álbum y del artista, comparar ediciones y elegir imágenes para cada parte de la caja.

Con **AIMP** también puedes usar imágenes de la carpeta de la canción y guardar copias allí. La [guía de uso](LEEME.txt) explica los nombres y formatos admitidos.

En **Ajustes** puedes mostrar u ocultar la letra, el CD y las barras de nivel, cambiar el acabado de la caja y ajustar la velocidad de giro. Usa **Restaurar ajustes** para recuperar los valores visuales predeterminados.

## Compilar desde el código fuente

Necesitas Visual Studio con C++, el SDK de Windows y CMake 3.24 o posterior. Descarga los encabezados del SDK de AIMP 5.40 siguiendo [estas instrucciones](sdk/README.txt). Después ejecuta `iniciar.cmd` o compila desde la raíz del proyecto.

```
cmake -S . -B build -A x64
cmake --build build --config Release
```

El ejecutable con los recursos incluidos se genera en `build\bin\Release\DiscScene.exe`.

Para modificar la geometría de la caja, edita y ejecuta `tools/build_miau_case.py` antes de compilar.

## Créditos

La fuente Permanent Marker Regular se distribuye bajo Apache License 2.0. Consulta la [licencia](resources/fonts/LICENSE.txt) y la [fuente original](resources/fonts/SOURCE.txt).
