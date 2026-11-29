# markterm

A terminal that stays faithful to VT/xterm behaviour but understands **one new
escape code**: a private OSC sequence that registers a `<mark>` element — a line
of text that scrolls across the row and wraps back to the start when it reaches
the end. Scrollback (`Shift+PgUp`/`PgDn`) and normal terminal semantics are
preserved; everything else is standard.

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

The PTY backend is `terminal_interceptor` (git submodule); markterm only adds
the screen model, the marquee element and the renderer.

## Build / test

```sh
git submodule update --init --recursive
make          # builds the backend first
make test     # VT unit tests + PTY end-to-end smoke test
make demo     # arranca markterm (igual que ./markterm)
```

**Flujo normal:** primero entra en markterm y después ejecuta los scripts
desde su terminal. Los escape codes son privados del puente y solo funcionan
dentro de él:

```sh
./markterm
$ python3 scripts/markterm-demo-cascade.py
$ python3 scripts/markterm-demo-toolbar.py
```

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
$ python3 scripts/markterm-slider.py 6 Volumen 50 100
```

Cada script solo **registra** el elemento y termina; el elemento queda vivo en
markterm como un componente HTML, en su propia línea, con el prompt funcionando
debajo. markterm gestiona los clics y las respuestas de diálogo **sin imprimir
nada**: no aparece ningún `BOTON ...`, `URL: ...` ni `DIALOGO valor: ...` en la
terminal. Las acciones internas (subir una barra, crear elementos, cerrar
modales) siguen ejecutándose. Si quieres ver esos eventos para depurar, arranca
con `MARKTERM_EVENTS=1 ./markterm`.

### Selección de texto

markterm captura el ratón para que los clics lleguen a los elementos. Para
seleccionar texto, pulsa **F12**: desactiva la captura (`?1000l/1006l`) y el
terminal anfitrión vuelve a manejar el ratón; vuelve a pulsar F12 para
reactivar los clics. También puedes arrancar directamente sin captura:

```sh
MARKTERM_NO_MOUSE=1 ./markterm
```

En terminales que respetan Shift+arrastre también puedes seleccionar sin F12.

`<input>` y `<dialog>` se dibujan como una **ventana flotante centrada**: borde
redondeado, título, prompt y campo de entrada resaltado, con el resto de la
pantalla atenuado. CR envía el valor y cierra la ventana; Esc la cancela. La
ventana no se pisa con el prompt: se superpone y, al cerrarse, reaparece el
contenido anterior.

`<select>` comparte la ventana flotante: clic para abrir, teclea `1..N` y Enter
para elegir. El `<toast>` es una notificación flotante abajo a la derecha que se
cierra sola. Checkbox, slider, tabs, tabla y enlace son componentes en línea
con los que se interactúa con el ratón; ninguno captura el teclado.

Las acciones de un botón pueden encadenarse con `+` (un `+` literal se escribe
`\+`) y crear otros elementos: `progress|<id>|<delta>`, `input|<id>|<prompt>`,
`dialog|<id>|<prompt>`, `details|<id>|<summary>|<body>`, `link|<url>|<label>`,
`progress|0|<delta>` (id 0 = última barra creada; permite varios toolbars),
`mark|<texto>`, `hr`, `close|<id>`, `check|<id>`, `slider|<id>|<delta>`,
`tab|<id>|<indice>`, `row|<id>|<indice>`, `select|<id>` y
`toast|<texto>|<ticks>`. markterm las ejecuta internamente, sin scripts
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
$ python3 scripts/markterm-demo-app.py               # markterm Studio: app con 3 paneles
```

**markterm Studio** (`markterm-demo-app.py`) es una app completa hecha solo con
elementos: pestañas que cambian de panel, checkboxes que suman progreso, un
`<edittext>` para escribir tareas, sliders, un `<select>` de tema que cambia
los colores reales, un grupo de radio, tablas, badges, botones que encadenan
acciones, medidores, toasts, `<details>` y enlaces. Todo se gestiona dentro de
markterm: ningún script se queda escuchando. Necesita ~30 filas de terminal.

Interacción:

- Clic en una pestaña cambia de panel; el pie permanece visible.
- En `<select>` puedes teclear `1..N` o usar **↑/↓** y Enter. Esc cancela.
- Clic en `[ Nombre: ... ]` enfoca el `<edittext>`; escribe, Enter ejecuta su
  acción y Esc cancela.
- Clic en un medidor o una fila de la tabla muestra su valor (acción vía
  `OSC 9929`).

Nuevos escapes: `9929;<id>;<acción>` (acción genérica), `9930;<0..2>` (tema:
auto/claro/oscuro), `9931;<id>;<label>;<valor>;<acción>` (edittext). Acciones:
`theme|<n>` (o `theme|sel` desde un select), `meteradd|<id>|<delta>`.

`<details>` es un bloque real: al desplegar inserta sus líneas justo debajo y
desplaza todo lo posterior hacia abajo; al plegar lo deshace y todo vuelve
arriba. Un botón con `details|...` crea el bloque en su propia fila, no al final.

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
ESC ] 9903 BEL              draw a full-width white separator (<hr>) on this row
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
