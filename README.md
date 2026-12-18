# markterm

A terminal that stays faithful to VT/xterm behaviour but understands a
**private OSC family** for registering inline elements: `<mark>`, links,
progress bars, buttons, forms, tables, Unicode `<sparkline>`, truecolor `<image>`
(with native kitty graphics when the host supports it) and a VideoView that
plays real MP4/video files through ffmpeg, among others.
Elements are anchored to stable lines, survive scrollback, and never modify the
underlying VT model. Scrollback (`Shift+PgUp`/`PgDn`) and normal terminal
semantics are preserved; everything else is standard. La galería interactiva
`scripts/markterm-demo-gallery.py` reúne todos los componentes en el flujo
normal de la shell, sin pantalla completa: los controles siguen vivos y el
prompt queda disponible debajo.

Supported VT behaviour includes UTF-8 (including wide characters), 8/16-colour
and 24-bit SGR attributes, cursor movement/save/restore, insert/delete of lines
and characters, scroll regions, alternate screen, tab stops, bracketed paste,
DSR/DA replies to the child, and 500 lines of scrollback. While scrolled back,
the top rows come from history and the live screen is shown below them, so the
whole grid stays filled like a real terminal. Scrolling updates only the cells
that changed (no full-screen clear), avoiding escape-code bursts. The screen state is
allocated statically (~5 MB), so markterm also works under a 1 MB stack limit.

Rendering is differential: only changed cells are written (coalesced into runs),
so an idle screen emits zero bytes and a moving `<mark>` costs a few bytes per
frame at 40 fps instead of redrawing the whole grid.

The PTY backend is `terminal_interceptor` (git submodule); markterm adds the
screen model, the element/overlay system and the differential renderer.

## Build / test

```sh
git submodule update --init --recursive
make            # compila el backend y markterm
make test       # unitarios + E2E
make sanitize   # ASan/UBSan (Linux/macOS)
make lint       # warnings estrictos y -Werror
make fuzz       # libFuzzer (requiere clang)
make snapshot   # regenera tests/golden/* desde las demos

make demo       # arranca markterm (igual que ./markterm)
```

## Debug / snapshots

```sh
./markterm --dump-state /tmp/state.json -- python3 scripts/markterm-gallery.py
python3 tests/render_snapshot.py /tmp/state.json --text
python3 tests/render_snapshot.py /tmp/state.json --png /tmp/state.png
```

`vt_dump_json()` y `--dump-state` exportan estado estructurado (rows, cursor, elementos activos, texto renderizado y celdas `cp/fg/bg/attr`) para inspección, golden tests y artefactos visuales. Con `--dump-state PATH` la sesión sigue viva: `kill -USR1 <pid>` vuelca el estado actual a `PATH` sin cerrarla, y cada nuevo `SIGUSR1` reemplaza el archivo.

Con `MARKTERM_DIAG_GEOMETRY=1` cada elemento activo del dump incluye además un objeto `geometry` con la geometría efectiva compartida: `visible`, `anchor`, `top`, `left`, `cols`, `rows`, `full_cols`, `full_rows`, `actual_height`, `src_x/y/w/h`, `clipped_*`, `cursor_x/y`. Es opcional y permite auditar recortes y colocación Kitty sin asumir una relación píxel/celda.

## CI

GitHub Actions (`.github/workflows/ci.yml`) ejecuta `make lint`, build, `make test`, `make sanitize` y `make snapshot` en Ubuntu y macOS, instalando `ffmpeg`/`ffprobe` para que los E2E de vídeo se ejecuten de verdad.

- `main.c` — bucle principal PTY/host, entrada de ratón/teclado, orquestación.
- `vt_core.c` — estado VT, buffers, scrollback, SGR, utilidades compartidas.
- `vt_parser.c` — parser VT/CSI/OSC y dispatch de secuencias.
- `vt_elements.c` — elementos interactivos, acciones y overlays lógicos.
- `vt_render.c` — render diferencial, composición de overlays y `vt_dump_json`.
- `vt_internal.h` — interfaz interna compartida entre módulos VT.
- `vt.h` — API pública y estructuras VT.
- `scripts/` — demos por elemento y demos compuestas (`*-demo-*.py`, `markterm-gallery.py`, `markterm-demo-gallery.py`, `markterm-stress.py`, `markterm-demo-http.py`).
- `tests/test_vt.c` — tests unitarios del VT.
- `tests/e2e.py` — E2E sobre PTY; soporta `--dump-state`, volcado en vivo por `SIGUSR1` y snapshots JSON.
- `tests/render_snapshot.py` — renderiza dumps JSON a texto/PNG.
- `fuzz/fuzz_vt.c` — harness libFuzzer.
```

**Flujo normal:** primero entra en markterm y después ejecuta los scripts
desde su terminal. Los escape codes son privados del puente y solo funcionan
dentro de él:

```sh
./markterm
$ python3 scripts/markterm-demo-cascade.py
$ python3 scripts/markterm-demo-toolbar.py
```

También se puede envolver un comando (`./markterm python3 script.py`): si al
terminar deja elementos vivos, markterm lanza una shell en el mismo PTY para
seguir trabajando debajo. Sin elementos, sale con el código del comando.

Otras opciones: `./markterm --demo` (mark + separador al arrancar),
`./markterm --help`, `./markterm --version`.

## Scripts por elemento

Cada utilidad emite un elemento y, cuando tiene interacción, imprime lo que
recibe del hijo. **Solo funcionan dentro de markterm** (exporta `MARKTERM=1`);
fuera de él terminan con un mensaje explicativo.

Dentro de la terminal de markterm:

```sh
$ python3 scripts/markterm-mark.py "Hola"
$ python3 scripts/markterm-hr.py
$ python3 scripts/markterm-speed.py 12
$ python3 scripts/markterm-link.py https://example.com ENLACE
$ python3 scripts/markterm-progress.py 1 10     # crear (id repetido = nueva barra)
$ python3 scripts/markterm-progress-set.py 1 90 # actualizar la barra con id 1
$ python3 scripts/markterm-progress-new.py 40   # barra nueva con id único
$ python3 scripts/markterm-button.py 9 Pulsar "HECHO"
$ python3 scripts/markterm-details.py 3 Resumen "cuerpo"
$ python3 scripts/markterm-input.py 5 "Nombre:"
$ python3 scripts/markterm-dialog.py 6 "¿Continuar?"
$ python3 scripts/markterm-checkbox.py 1 Aceptar 'toast|OK|40' 0
$ python3 scripts/markterm-select.py 2 Color 'Rojo|Verde|Azul' 0
$ python3 scripts/markterm-tabs.py 3 'Uno|Dos' 'texto1|texto2' 0
$ python3 scripts/markterm-toast.py 4 Aviso 60
$ python3 scripts/markterm-table.py 5 'Nombre|Edad' 'Ana|30' 'Luis|40'
$ python3 scripts/markterm-demo-gallery.py   # galería integral en la shell
$ python3 scripts/markterm-slider.py 6 Volumen 50 100
$ python3 scripts/markterm-sparkline.py 7 CPU 12,30,24,55,70 100
$ python3 scripts/markterm-spinner.py 7 Cargando braille
$ python3 scripts/markterm-image.py 8 foto.png 50
$ python3 scripts/markterm-video.py 9 video.mp4 --cols 48 --rows 9 --fps 12
```

`$ python3 scripts/markterm-demo-http.py` (cliente HTTP no bloqueante, con
sparkline de latencia en milisegundos)

Cada script solo **registra** el elemento y termina; el elemento queda vivo en
markterm como un componente HTML, en su propia línea, con el prompt funcionando
debajo. markterm gestiona los clics y las respuestas de diálogo **sin imprimir
nada**: no aparece ningún `BOTON ...` ni `DIALOGO valor: ...` en la terminal.
La excepción visible es el clic en un enlace: muestra su URL y, además, la copia
al portapapeles del anfitrión con `OSC 52`. Las acciones internas (subir una
barra, crear elementos, cerrar modales) siguen ejecutándose. Si quieres ver esos
eventos para depurar, arranca con `MARKTERM_EVENTS=1 ./markterm`.

### Selección de texto

markterm captura el ratón para que los clics y el arrastre lleguen a los
elementos (`1000` + `1002` para movimiento mientras se pulsa + `1006` SGR).
Para seleccionar texto, pulsa **F12**: desactiva la captura
(`?1000l/?1002l/?1006l`) y el terminal anfitrión vuelve a manejar el ratón;
vuelve a pulsar F12 para reactivar los clics. También puedes arrancar
directamente sin captura:

```sh
MARKTERM_NO_MOUSE=1 ./markterm
```

En terminales que respetan Shift+arrastre también puedes seleccionar sin F12.

### Salir y Ctrl+C

**Ctrl+C** se reenvía al PTY hijo como en cualquier terminal: interrumpe el
proceso en primer plano y devuelve el prompt a la shell, sin cerrar markterm.
**Ctrl+D/Z/L/R** y las señales de trabajo (`SIGINT`, `SIGTSTP`, `SIGCONT`) siguen
el mismo camino que en una shell normal. La salida explícita de markterm es
**F10** (o `exit` en la shell); `SIGTERM`/`SIGHUP` también restauran el terminal
anfitrión antes de salir.

### Navegación por teclado

Pulsa **F6** para entrar en el modo de foco: el elemento visible se resalta
subrayado y en negrita. **↑/↓/←/→**, **Tab** y **Shift+Tab** recorren los controles en
orden visual; **Enter** activa el enfocado. Esc no se usa porque debe llegar a
la shell como cancelación: vuelve a pulsar **F6**, o escribe una tecla
imprimible, para salir del modo foco y devolver el teclado a la shell.

`<input>` y `<dialog>` se dibujan como una **ventana flotante centrada**: borde
redondeado, título, prompt y campo de entrada resaltado, con el resto de la
pantalla atenuado. CR envía el valor y cierra la ventana; Esc la cancela. La
ventana no se pisa con el prompt: se superpone y, al cerrarse, reaparece el
contenido anterior.

`<select>` comparte la ventana flotante: clic para abrir, teclea `1..N` y Enter
para elegir. El `<toast>` es una notificación flotante abajo a la derecha que se
cierra sola. Checkbox, slider, tabs, tabla y enlace son componentes en línea
con los que se interactúa con el ratón; ninguno captura el teclado. Al hacer
clic en un `<a>`, markterm muestra la URL y la copia al portapapeles del
anfitrión con `OSC 52`.

`<menu>` es un botón con desplegable flotante: `OSC 9939;<id>;<etiqueta>;<item[=acción]~item2…>;<índice> BEL`.
Cada ítem ejecuta su propia acción (si no lleva `=`, la acción genérica del
menú); al elegir, la cabecera muestra la opción activa. El clic lo abre y
`1..N`, ↑/↓ y Enter eligen; Esc cancela.

`<list>` es un ListView real: `OSC 9940;<id>;<título>;<item1|item2…>;<índice>[;<filas>] BEL`.
Inserta filas de texto bajo su cabecera, igual que `<details>`, así que
scrollean con la pantalla; la ventana es de hasta 12 filas. Tiene scroll
interno: la rueda del ratón sobre la lista desplaza su ventana sin mover el
scrollback (y vuelve a consumir el evento si ya está en un extremo). Clic en
una fila para seleccionarla (la cabecera refleja la elección) y acciones
`list|<id>|<índice>` y `listscroll|<id>|<delta>` para controlarlo desde un
botón. `scripts/markterm-demo-widgets.py` combina menú, lista y spinner.

`<tabs>` admite un sexto campo opcional `base_grupo`:
`OSC 9917;<id>;<tabs>;<bodies>;<índice>;<base> BEL`. Sin él usa los grupos
`1..N`; con base `B` usa `B..B+N-1`. Así pueden coexistir varias pestañas
independientes en la misma pantalla (`scripts/markterm-demo-gallery.py`).

`<slider>` se puede arrastrar con el botón pulsado: el evento de movimiento
SGR actualiza el valor en vivo y solo el botón (o una acción `slider`) decide
el valor final; al soltar se libera el arrastre.

`<table>` admite filas multilínea: si la especificación de filas contiene `~`
en vez de `;`, cada fila ocupa una fila VT real (se insertan/eliminan líneas
como en `<details>`) y se renderiza cabecera + celdas. La acción
`tablesort|<id>|<columna>` ordena de forma numérica/estable (0 = primera
columna de datos) y conserva la selección; hacer clic en una fila la
selecciona directamente.

`<details>` puede anidarse y operar desde el historial: dentro de su cuerpo,
una línea que empieza por `+ ` define un hijo con sintaxis
`+ <summary>|<linea1^linea2…>`. Al plegar el padre se pliegan sus hijos; al
expandir/plegar un `<details>` anclado en scrollback se insertan o borran filas
en el anillo de historial sin perder la vista ni resetear el scroll.

`<sparkline>` dibuja un historial compacto con bloques Unicode y el último
valor: `OSC 9936;<id>;<etiqueta>;<v1,v2,...>;<max>[;<unidad>] BEL`. Se actualiza
desde el hijo con `OSC 9929;sparkpush|<id>;<valor>` (añade una muestra) o
`sparkset|<id>;<v1,v2,...>` (reemplaza la serie). Sin unidad muestra el
porcentaje; con unidad muestra el valor real, por ejemplo `240ms`. Conserva
las últimas 32 muestras; el clic muestra el valor actual. Es ideal para CPU,
latencia o tendencias sin ocupar varias filas.

`<image>` dibuja una imagen local en color verdadero: `OSC 9937;<id>;<etiqueta>;<ruta> BEL`.
La ruta debe apuntar a un PPM P6 (el script `markterm-image.py` convierte antes
PNG/JPEG con Pillow y también acepta PPM sin dependencias). Cada celda usa `▀`:
el píxel superior va en el color de primer plano y el inferior en el de fondo,
con dos filas de píxeles por fila de terminal. El overlay ocupa varias filas,
sobrevive al scrollback y no modifica el modelo VT. Registrar el mismo `id`
recarga la imagen en su línea. La acción interna `imageload|<id>|<ruta>` hace
lo mismo desde un botón, lo que permite selectores como la demo (Aurora/Oceano)
sin que el hijo tenga que volver a escribir.

### Gráficos nativos (kitty)

Cuando el terminal anfitrión habla el [protocolo de imágenes de kitty](https://sw.kovidgoyal.net/kitty/graphics-protocol/),
markterm transmite cada imagen una sola vez en RGB crudo (`a=t,f=24`, base64
troceado) y la coloca sobre la rejilla con `a=p`: escala real, sin limitarse a
los medios bloques. Al recargar con el mismo `id` se reenvía la imagen y al
salir o eliminarla se borra del host. Los medios bloques siguen dibujándose
debajo como respaldo (y son lo que refleja `--dump-state`), así que nada cambia
en terminales sin soporte.

La detección es automática con `TERM=*kitty`, `KITTY_WINDOW_ID` o
`TERM_PROGRAM=ghostty`; dentro de `tmux`/`screen` queda apagada porque las APC
necesitan passthrough explícito. Se puede forzar con
`MARKTERM_GRAPHICS=kitty` (por ejemplo en WezTerm, que soporta el protocolo pero
perfora la imagen al reescribir celdas) o desactivar con
`MARKTERM_GRAPHICS=off`. No se implementa sixel: exigiría cuantizar a paleta y
no aporta ventaja en kitty.

### VideoView

`VideoView` no añade otro protocolo de gráficos: reutiliza `<image>` y cambia
su frame. Un clip es un **archivo de vídeo real** (mp4, mkv, webm…). El motor
arranca `ffmpeg` como decodificador, lee frames RGB24 de su tubería cuando toca
(`vt_tick`, 40 Hz) y los publica en el `<image>` del stage; `ffprobe` da la
duración para la barra y la línea de tiempo. No hay frames pre-renderizados ni
un proceso hijo reemitiendo la imagen: el script registra el clip y termina.
El reloj del bucle principal manda: si el render tarda, se saltan ticks en vez
de reproducir a cámara lenta.

Como el estado está en markterm, los botones funcionan sin ningún proceso
escuchando: pausa, seek (reinicia el decodificador con `-ss`), cambio de clip y
`graphtoggle` (kitty/unicode) son acciones normales. Con kitty cada frame se
transmite y recoloca una sola vez; en modo unicode se pinta con medios bloques
`▀` y color verdadero. La línea de estado muestra el modo activo (`kitty` o
`unicode`). El stage se decodifica al doble de resolución por eje que la
rejilla de medios bloques: unicode muestrea esa imagen hacia abajo y kitty la
coloca nativa en las mismas celdas, así que en kitty se ve más definida sin
redecodificar al cambiar de modo. `scripts/markterm-demo-video.py` genera (o
recibe) tres MP4 de 4 s y monta la interfaz; `scripts/markterm-video.py`
reproduce cualquier archivo que ffmpeg entienda. Requiere `ffmpeg` y `ffprobe`
en el `PATH`. El uso normal es ejecutarlos **dentro** de markterm: el script
termina y el prompt sigue disponible debajo del vídeo. El stage se centra,
reserva exactamente sus filas y, si se desplaza más allá de la ventana, se
recorta por arriba o por abajo sin invadir controles ni prompt. Si los lanzas como
comando envuelto (`./markterm python3 scripts/markterm-demo-video.py ...`),
markterm abre una shell en el mismo PTY cuando el script termina y deja
elementos vivos, así que el prompt también queda disponible debajo del clip.
En ambos casos se sale con `exit` (o F10).

Las acciones de un botón pueden encadenarse con `+` (un `+` literal se escribe
`\+`) y crear otros elementos: `progress|<id>|<delta>`, `input|<id>|<prompt>`,
`dialog|<id>|<prompt>`, `details|<id>|<summary>|<body>`, `link|<url>|<label>`,
`progress|0|<delta>` (id 0 = última barra creada; permite varios toolbars),
`mark|<texto>`, `hr`, `hr|<id>`, `close|<id>`, `check|<id>`, `slider|<id>|<delta>`,
`tab|<id>|<indice>`, `row|<id>|<indice>`, `select|<id>`,
`imageload|<id>|<ruta>`, `videoset|<idx>|<archivo>|<fps>|<cols>|<filas>`,
`videostage|<id-image>|<id-barra>|<id-estado>`, `video|<idx>`,
`videopause`, `videonext`, `videoprev`, `videoseek|<frames>`,
`tablesort|<id>|<col>`, `list|<id>|<índice>`, `listscroll|<id>|<delta>`
y `toast|<texto>|<ticks>`. markterm las ejecuta internamente, sin scripts
escuchando.

Muestras combinadas (ejecutarlas **dentro** de markterm):

```sh
$ python3 scripts/markterm-demo-progress-button.py   # barra + botón
$ python3 scripts/markterm-demo-cascade.py           # botón -> diálogo
$ python3 scripts/markterm-demo-chain.py             # botón -> details + mark
$ python3 scripts/markterm-demo-toolbar.py           # barra, +, -, link, hr
$ python3 scripts/markterm-demo-form.py              # checkbox + select + slider + toast
$ python3 scripts/markterm-demo-dashboard.py         # tabs + tabla + barra + toast
$ python3 scripts/markterm-demo-settings.py          # checkboxes encadenados + ajustes
$ python3 scripts/markterm-demo-unfold.py            # botón crea details; el contenido baja/sube
$ python3 scripts/markterm-demo-gallery.py           # galería integral en la shell normal
$ python3 scripts/markterm-demo-app.py               # markterm Studio: app de dos columnas
$ python3 scripts/markterm-demo-style.py             # Style Lab: paleta y estilos en vivo
$ python3 scripts/markterm-demo-image.py             # ImageView: Aurora/Oceano con botones
$ python3 scripts/markterm-demo-video.py            # VideoView: tres MP4, pausa, seek y cambio de clip
$ python3 scripts/markterm-video.py 99 video.mp4 --cols 48 --rows 9 # un MP4 real
```

**markterm Studio** (`markterm-demo-app.py`) es una app de dos columnas hecha
con elementos y unas pocas barras ANSI. Sus tres secciones (Tareas, Ajustes y
Estado) comparten un viewport de 6 filas: datos a la izquierda, acciones a la
derecha y una regla vertical fija entre ambas. Al cambiar de pestaña los
elementos de la sección anterior se ocultan y la nueva ocupa exactamente las
mismas filas, sin huecos. Incluye un `<edittext>`, sliders, un `<select>` de
tema que cambia los colores reales, radio, tabla, badges, medidores, toasts,
`<text>` para las tarjetas de título, un `<sparkline>` para el historial de CPU
y botones que encadenan acciones. El pie tiene un chip de estado global que
refleja la última acción, y Refrescar lanza un helper que lee CPU, memoria y red
reales con `spawn`; cada lectura añade una muestra al sparkline. Todo se
gestiona dentro de markterm: ningún script se queda escuchando. Necesita al
menos 80 columnas y ~12 filas; si la terminal es más estrecha, avisa y termina
sin dibujar.

Interacción:

- Clic en una pestaña cambia de panel; el pie permanece visible.
- En `<select>` puedes teclear `1..N` o usar **↑/↓** y Enter. Esc cancela.
- Clic en `[ Nombre: ... ]` enfoca el `<edittext>`; escribe, Enter ejecuta su
  acción y Esc cancela.
- Clic en un medidor, un sparkline o una fila de la tabla muestra su valor
  (acción vía `OSC 9929`).

Nuevos escapes: `9929;<id>;<acción>` (acción genérica), `9930;<0..2>` (tema:
auto/claro/oscuro), `9931;<id>;<label>;<valor>;<acción>` (edittext), `9934;<id>;<texto>`
(etiqueta estática), `9935;<columna>` (columna de los siguientes
elementos), `9936;<id>;<label>;<v1,v2,...>;<max>[;<unidad>]` (sparkline),
`9938;<id>;<etiqueta>[;<estilo>]` (spinner), `9939;<id>;<etiqueta>;<items>;<índice>`
(menú desplegable) y `9940;<id>;<título>;<items>;<índice>[;<filas>]` (ListView).
Acciones:
`theme|<n>` (o `theme|sel` desde un select), `meteradd|<id>|<delta>`,
`sparkpush|<id>|<valor>` y `sparkset|<id>|<v1,v2,...>`.

### Estilo de los elementos

Cada elemento puede tener su propio color de texto, color de fondo y
atributos SGR. `OSC 9932;<fg>;<bg>;<attrs> BEL` fija el estilo de los
elementos que se registren a continuación; `OSC 9933;<id>;<fg>;<bg>;<attrs>
BEL` cambia el de uno ya creado (id 0 = toast activo). Los colores aceptan
nombres (`sky`, `green`, `amber`, `ink`, ...) o `#rrggbb`; `-` deja el canal
igual. `attrs` admite `bold`, `dim`, `italic`, `underline`, `reverse`,
`strike` y `none`. La acción `style|<id>|<fg>|<bg>|<attrs>` permite cambiar
colores en vivo desde un botón. `scripts/markterm_style.py` agrupa la paleta
y los ayudantes usados por las demos (`style`, `style_element`, `THEMES`).

`<details>` es un bloque real: al desplegar inserta sus líneas justo debajo y
desplaza todo lo posterior hacia abajo; al plegar lo deshace y todo vuelve
arriba. Un botón con `details|...` crea el bloque en su propia fila, no al final.
Los details anidados (`+ hijo|lineas`) se pliegan con su padre y funcionan
también cuando el ancla está en scrollback.

### Geometría, recorte y CPU

Todos los componentes gráficos (reserva, Kitty, Unicode, clipping, scrollback,
interacción, dump y resize) usan la misma función `vt_element_geometry()`.
Calcula la geometría visible común: recorta por los cuatro lados contra la
pantalla/paneles/altura real del overlay y mapea proporcionalmente el borde de
celda al píxel (`hidden * W / full_cols`) sin suponer relación píxel/celda. Kitty
coloca la imagen con esa geometría efectiva (incluido `src_x/y/w/h`) y solo
redibuja cuando cambia; los vídeos nunca invaden el prompt porque la reserva
también pasa por la misma geometría.

Los componentes se guardan en heap dinámico (`marks`/`image_slots` crecen x2
desde 64), por lo que no hay límite de 64. Al salir del anillo de scrollback se
marcan como expulsados, se desactivan y liberan sus píxeles; ocultarse en un
panel o en pantalla alternativa no es expulsión y se conserva para volver.
El reloj solo despierta con animación visible (`vt_needs_tick`): spinners ocultos,
vídeos pausados o componentes fuera de pantalla no consumen CPU. Al redimensionar
la terminal se reflujan las filas al historial y se recorta/ajusta la geometría
sin perder componentes ni el prompt. `MARKTERM_DIAG_GEOMETRY=1` registra la
geometría efectiva en el dump para diagnóstico.

Ejemplo completo (barra + botón que la sube al hacer clic):

```sh
./markterm
$ python3 scripts/markterm-demo-progress-button.py
$ # clic en [ Subir ] tres veces -> barra al 30%
```

## The new escape code

```
ESC ] 9901 ; <text> BEL     register a <mark> on the current row
ESC ] 9902 BEL              clear all marks and separators
ESC ] 9903[;<id>] BEL       draw a full-width white separator (<hr>) on this row
ESC ] 9904 ; <cps> BEL      set default speed for new marks (1..60 cells/sec)
```

`MARKTERM_SPEED=<cps>` sets the same default from the environment. Marks move
at 8 cells/second by default; the screen and the host cursor are restored
exactly as they were when markterm exits.

The full element family is documented in `ELEMENTS.md`: `<a>` (OSC 9905),
`<progress>` (9907), `<button>` (9908/9909/9910), `<details>` (9913) and modal
`<input>`/`<dialog>` (9911/9912/9914). Buttons and details respond to mouse
clicks; modal elements capture input until CR/ESC and reply to the child with
the typed value.

A `<mark>` or `<hr>` is part of the current screen: `clear` (`CSI 2J`/`3J`), a
full reset (`ESC c`), an erased line, a switch of alternate screen, or the line
scrolling off the display all remove it. `Shift+PgUp`/`PgDn` scroll the
scrollback (modifier variants such as `CSI 5;2~` and mouse-wheel reports
`CSI <64/65 … M` or X10 `ESC [ M` are handled too) and are never forwarded to
the shell as history commands. markterm enables SGR mouse reporting
(`CSI ?1006h`) on the host terminal at startup and disables it on exit, so the
wheel reaches the bridge instead of scrolling the host's own scrollback.
Up/Down arrows are still forwarded: those remain shell history. Writing (or
pasting) anything while scrolled back snaps the view back to the live bottom,
as a normal terminal does.

For example:

```sh
printf '\033]9901;Hola markterm\007'
```

The text advances one cell every 50 ms and reappears at the left edge after
leaving the right edge. Marks are rendered with bold+underline and are attached
to a stable line identity: they follow their line into the scrollback and
reappear (at their current offset) when that line is visible again.
The underlying terminal cells are untouched, so normal output and scrollback
still work. Oversized CSI parameters are clamped/saturated so malicious output
cannot corrupt the screen buffer.

## License

GPLv3.
