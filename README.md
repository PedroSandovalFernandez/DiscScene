# DiscScene

DiscScene es un visualizador portátil para Windows x64. Muestra la caja del álbum en 3D, el CD, las letras disponibles y las barras de nivel mientras escuchas música.

## Descargar y abrir

1. Descarga `DiscScene-portable-win-x64.zip` desde [Releases](../../releases).
2. Extrae el ZIP en una carpeta donde puedas escribir y abre `DiscScene.exe`.
3. Reproduce música en AIMP o en un reproductor compatible con las sesiones de medios de Windows.

Para actualizar, cierra DiscScene y extrae la nueva versión en la misma carpeta. Los ajustes y el arte se guardan junto al ejecutable. Consulta la [guía de uso](LEEME.txt) para configurar las imágenes locales y las descargas automáticas.

## Reproductores compatibles

- Con **AIMP**, DiscScene puede leer imágenes junto a la música y guardar copias si lo autorizas.
- Con otros reproductores (Spotify, navegador, etc.) usa la API de medios de Windows (GSMTC). Crea una carpeta por álbum en `Albums\Artista\Álbum` junto al ejecutable y guarda ahí la miniatura del reproductor.

La configuración portátil se guarda en `DiscScene.ini`. En Ajustes puedes importar un archivo INI de una versión anterior.

## Controles

- **Caja:** un clic la abre o la cierra; mantener presionado y arrastrar la gira. Al soltarla, a los 10 s vuelve a girar sola.
- **CD:** mantén pulsado el botón izquierdo para detener el giro. Arrastra alrededor del centro para girarlo a mano. Al soltarlo se reanuda el giro automático si está activado y hay música en reproducción.

La barra de iconos aparece al mover el ratón y se oculta sola. Tiene tres grupos: vistas (Frente, Trasera, Lomo, Abrir, Dentro, CD) | arte (elegir y buscar faltantes) | ajustes. Al pasar el ratón sobre un botón se muestra qué hace. La interfaz se dibuja con Direct2D para que la descarga de arte (que usa GDI+ en segundo plano) no frene la animación. Si algún frame tarda más de 50 ms, queda anotado en `slow_frames.log` junto al exe.

## Caja

Para cambiar las medidas o los detalles de la caja, edita `tools/build_miau_case.py` y ejecútalo antes de compilar para regenerar `resources/jewelcase-miau.miaumesh`.

## Escena y biblioteca

La escena usa la caja 3D y un CD con panel 2D opcional. En Ajustes puedes cambiar
la visibilidad, el giro, las letras, las barras de nivel y el acabado. En Arte
puedes buscar por álbum y artista, elegir archivos y guardar las selecciones.

Los datos se guardan junto a DiscScene.exe en DiscScene.ini y Albums.
Las imágenes de la biblioteca son opcionales. AIMP proporciona la ruta real del
archivo y permite guardar copias junto a la música cuando se activa esa opción.
Consulta LEEME.txt para ver los nombres y formatos.

## Compilar desde el código fuente

Necesitas Visual Studio con C++, el SDK de Windows y CMake 3.24 o posterior. Descarga los encabezados del SDK de AIMP 5.40 siguiendo [estas instrucciones](sdk/README.txt). Después ejecuta `iniciar.cmd` o compila desde la raíz del proyecto.

```
cmake -S . -B build -A x64
cmake --build build --config Release
```

Resultado: `build\bin\Release\DiscScene.exe`, un solo exe con los recursos incluidos.

## Créditos

La fuente Permanent Marker Regular se distribuye bajo Apache License 2.0. Consulta la [licencia](resources/fonts/LICENSE.txt) y la [fuente original](resources/fonts/SOURCE.txt).
