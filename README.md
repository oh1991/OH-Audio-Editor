# OH Audio Editor

Editor de audio nativo para Windows 10/11, construido en C++20 con MSVC. Usa procesamiento interno PCM float32 estéreo a 48 kHz, salida WASAPI con callback de baja latencia y FFmpeg portable para importar y exportar.

## Compilar

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
```

MSVC se configura explícitamente con `/utf-8` en `CMakeLists.txt` y el runtime se enlaza estáticamente. El ejecutable espera `tools/ffmpeg.exe` a su lado en el paquete portable.

## Funciones

- Forma de onda con selección por arrastre, selección extendida con Mayús, menú contextual con clic secundario, doble clic para seleccionar todo, zoom y desplazamiento horizontal.
- Reproducción/pausa, parada, cursor en tiempo real y reproducción de selección.
- Cortar, copiar, pegar, eliminar, pegar en otra ventana, historial de 20 niveles y guardar selección como.
- Panel `Un toque` (`U`) con Normalizar, Fundido de Entrada/Salida, Invertir y Silenciar. Es mutuamente excluyente con los demás paneles y participa en los tres botones recientes.
- `Ajuste general` incorpora Resample y Playback rate (8–96 kHz), con previsualización, bypass, reset y aplicación destructiva.
- Ajuste general, ecualizador de diez bandas, velocidad, tono, echo y reverb con bypass independiente por panel; doble clic sobre cada perilla para restaurar su valor predeterminado.
- Ecualizador derivado del DSP operativo de Padho: bandas `31`, `62`, `125`, `250`, `500`, `1K`, `2K`, `4K`, `8K` y `16K` en ±12 dB, más Master de 0–100% para mezclar la señal seca y procesada.
- El bloque de las diez bandas del ecualizador conserva una altura fija de 140 px, con etiquetas superiores e inferiores. Ajuste general, Ecualizador, Echo y Reverb incluyen presets portables con selector, alta mediante `+`, eliminación mediante `-`, importación/exportación individual y `Exportar todos` como un único paquete desde `▼`; los nombres se almacenan en UTF-8.
- Cada panel tiene `Activo/Bypass`, `Reset` individual y `Aplicar`. Reset sólo se habilita cuando el panel visible difiere de sus valores predeterminados y restaura únicamente sus controles.
- Paneles mutuamente excluyentes y reordenables desde `Paneles > Reordenar` o `R`. El orden asigna automáticamente `1`–`9` y `0` a los primeros diez paneles; los posteriores quedan sin atajo. La barra de herramientas contiene únicamente los tres paneles abiertos más recientemente, incluido `R` cuando corresponda.
- Echo y Reverb procesan cada cuadro de audio correctamente, omiten su DSP cuando están inactivos o bypassados y conservan baja latencia durante la reproducción.
- Menú `Archivo > Recientes` con los nombres de los ocho archivos abiertos más recientemente; la lista se conserva en la configuración portable.
- Barra de herramientas compacta y ocultable desde `Vista`: Abrir, Guardar con menú para guardar como/guardar selección, Pegar con menú para pegar en una ventana nueva y transporte dinámico `►`/`■`. Su visibilidad es persistente.
- Barras de menús, herramientas y estado controlables y persistentes desde `Vista`. Si la barra de menús está oculta, `Alt` la abre temporalmente y vuelve a ocultarse con otra pulsación, `Esc` o al abandonar el modo de menú.
- Menú `Reproducción` con repetición activable para reproducir en bucle el documento o la selección actual.
- Aplicación destructiva del mismo ecualizador de diez bandas usado en tiempo real y cambio independiente de velocidad/tono.
- Host VST2 de 64 bits con procesamiento por bloques de 512 muestras.
- Apertura, guardado, aplicación de efectos, velocidad/tono y VST muestran un diálogo de progreso con porcentaje centrado y botón `Cancelar`. Abrir/aplicar/VST no alteran el documento hasta completar; el guardado usa un archivo provisional y preserva el destino anterior si se cancela.
- Importación/exportación comprobada para MP3, MP4, WAV, WMA, M4A, M4B, OGG, Opus, FLAC, AAC, GSM, VOX, RAW, RSS y AMR.
- Los diálogos «Guardar audio como» y «Guardar selección como» incluyen «Atributos» debajo del tipo de archivo: calidad/tasa de bits, profundidad PCM, frecuencia y canales según el formato. El tipo elegido actualiza la extensión y los perfiles disponibles; Guardar conserva el perfil usado durante la sesión del documento.
- Cortar, eliminar, pegar, deshacer y rehacer ajustan inmediatamente el intervalo horizontal a la duración resultante. La vista completa sigue mostrando todo el audio y una vista ampliada conserva su escala mientras cabe en el documento.
- Rutas Unicode nativas; RSS en UTF-8, UTF-16LE o Windows-1252. RAW usa float32 little-endian, 48 kHz, estéreo. VOX usa Dialogic ADPCM mono a 8 kHz.
- Posición, tamaño y estado maximizado persistentes, con claves independientes, para la ventana principal, cada diálogo numérico, cada alerta, progreso, nombre de preset, importar/exportar preset, abrir audio, guardar audio, guardar selección y seleccionar VST. Cada carpeta portable tiene almacenamiento aislado en HKCU, con respaldo y migración automática desde `settings.ini`; admite tamaños pequeños y sólo reubica una ventana cuando quedó completamente fuera de los monitores disponibles.

## Atajos principales

| Acción | Atajo |
|---|---|
| Nuevo / Abrir / Guardar | `Ctrl+N` / `Ctrl+O` / `Ctrl+S` |
| Guardar como / selección | `Ctrl+Mayús+S` / `Ctrl+Alt+S` |
| Deshacer / Rehacer | `Ctrl+Z` / `Ctrl+Y` |
| Cortar / Copiar / Pegar | `Ctrl+X` / `Ctrl+C` / `Ctrl+V` |
| Pegar en ventana nueva | `Ctrl+Mayús+V` |
| Seleccionar todo | `Ctrl+A` |
| Reproducir/Pausa / Detener | `Espacio` / `Esc` |
| Mover cursor | `←` / `→` (con `Ctrl`, un segundo; con `Mayús`, extiende selección) |
| Zoom a selección / ver todo | `Mayús+A` (según exista selección) |
| Mostrar/ocultar paneles | `1`–`9`, `0` según el orden actual |
| Panel de efectos | `E` |
| Reordenar paneles | `R` |

## Distribución

La carpeta `dist/OH Audio Editor` es autocontenida. Puede copiarse completa a otra PC con Windows 10/11 x64; no requiere instalar Visual C++ ni FFmpeg.
