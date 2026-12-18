# Elementos propuestos (registro de diseño)

Todos los elementos se registran con una secuencia OSC privada y se renderizan
como overlay anclado a un `line_id` estable. Ninguno modifica el modelo VT
subyacente; el terminal anfitrión sigue viendo ANSI corriente.

Estado: **todos implementados** (ronda `ebfdeb0` + commit de elementos). `✓` = implementado y cubierto por tests unitarios y E2E.

| Elemento | Escape | Semántica | Interacción | Prioridad |
|---|---|---|---|---|
| `<mark>` | `OSC 9901;<texto> BEL` | texto que se desplaza y reaparece | salida pura | implementado |
| limpiar | `OSC 9902 BEL` | borra marks/separadores | salida pura | implementado |
| `<hr>` | `OSC 9903[;<id>] BEL` | línea blanca a todo lo ancho; id opcional para poder cerrarla | salida pura | implementado |
| velocidad | `OSC 9904;<cps> BEL` | cps por defecto (1..60) | salida pura | implementado |
| `<a>` | `OSC 9905;<url>;<label> BEL` | run subrayado anclado a línea; emite `OSC 8` al host | clic → `OSC 52` al portapapeles y URL visible; **no captura teclado** | 1 |
| `<progress>` | `OSC 9907;<id>;<0..100> BEL` (crea; id repetido → nueva barra), `OSC 9922;<id>;<0..100>` (actualiza por id), `OSC 9921;<0..100> BEL` (crea con id único) | barra reutilizando `VtMark`; ids de markterm ≥ 100000 no colisionan | salida pura, riesgo cero | 2 |
| `<button>` | `OSC 9908;<id>;<label> BEL`, `OSC 9909;<id>;<0/1> BEL` | región clicable; enable/disable | clic → `OSC 9910;<id>;click BEL` al hijo; **solo ratón**, Enter sigue a la shell | 3 |
| `<details>` | `OSC 9913;<id>;<summary>;<linea1~linea2…> BEL`; hijo anidado `+ <summary>|<linea1^linea2…>` | bloque plegable real: al expandir inserta líneas y desplaza el resto hacia abajo; al plegar lo revierte; los hijos con `parent_id` se pliegan con el padre y funciona también con el ancla en historial (inserta/borra filas del anillo sin resetear la vista) | clic cambia el estado | 4 |
| `<input>` / `<dialog>` | `OSC 9911/9912;<id>;<prompt> BEL` | modal flotante centrado, con borde y campo resaltado, que captura entrada hasta CR o ESC (cancela) | telón atenuado detrás; `OSC 9914;<id>;begin/end` abre/cierra; sin log por defecto (`MARKTERM_EVENTS=1` lo habilita); implementado | 5 |
| `<checkbox>` | `OSC 9915;<id>;<label>;<action>;<0/1> BEL` | casilla `[x]/[ ]` con etiqueta | clic conmuta y ejecuta su acción | implementado |
| `<select>` | `OSC 9916;<id>;<label>;<op1\|op2…>;<index> BEL` | valor en línea y menú flotante | clic abre; teclea `1..N` y Enter elige | implementado |
| `<tabs>` | `OSC 9917;<id>;<tab1\|tab2…>;<body1\|body2…>;<index>[;<base_grupo>] BEL` | pestañas con panel activo; `base_grupo` (6º campo) asigna los grupos `B..B+N-1` para tener pestañas independientes en la misma pantalla; acción `tab\|<id>\|<idx>` actualiza `active_group` | clic cambia de panel y ejecuta acción | implementado |
| `<toast>` | `OSC 9918;<id>;<text>;<ticks> BEL` | notificación flotante abajo a la derecha | se autocierra al caducar (`vt_tick`) | implementado |
| `<table>` | `OSC 9919;<id>;<header>;<row>…` (compacta, filas con `;`) o filas con `~` (multilínea: inserta una fila VT real por fila); acción `tablesort\|<id>\|<columna>` | cabecera y filas; orden numérico/estable conservando la selección | clic selecciona directamente una fila; las multilínea comparten geometría/clipping | implementado |
| `<slider>` | `OSC 9920;<id>;<label>;<value>;<max> BEL` | barra con valor y etiqueta | clic en la barra ajusta; arrastrar con el botón pulsado (movimiento SGR `?1002`) actualiza en vivo y soltar libera | implementado |
| `<radio>` | `OSC 9923;<id>;<op1\|op2…>;<index> BEL` | grupo de opciones mutuamente excluyentes en línea | clic selecciona una | implementado |
| `<badge>` | `OSC 9925;<id>;<texto>;<action> BEL` | etiqueta resaltada | clic ejecuta acción | implementado |
| `<meter>` | `OSC 9928;<id>;<label>;<value>;<max> BEL` | medidor segmentado de solo lectura | clic muestra el valor | implementado |
| `<edittext>` | `OSC 9931;<id>;<label>;<valor>;<action> BEL` | campo de texto en línea; clic lo enfoca, Enter ejecuta su acción, Esc cancela | captura teclado solo mientras tiene el foco | implementado |
| `<text>` | `OSC 9934;<id>;<texto> BEL` | etiqueta estática de una línea, con estilo y asignada a un panel | salida pura; el clic se consume sin efecto | implementado |
| `<sparkline>` | `OSC 9936;<id>;<label>;<v1,v2,...>;<max>[;<unidad>] BEL`; acciones `sparkpush\|<id>\|<valor>`, `sparkset\|<id>\|<valores>` | historial compacto de hasta 32 muestras con bloques Unicode y último valor; `unidad` opcional permite `240ms` en vez de `%`; se actualiza sin crear filas | clic muestra el último valor; el hijo puede añadir muestras | implementado |
| `<image>` | `OSC 9937;<id>;<label>;<path> BEL`; acción `imageload\|<id>\|<path>` | imagen PPM P6 local como overlay multfila; con kitty se transmite en RGB nativo (`a=t`) y se coloca (`a=p`), y siempre queda el respaldo de medios bloques `▀` (píxel superior en `fg`, inferior en `bg`); mismo id recarga y conserva la línea | clic consume; `imageload` permite selectores; no captura teclado | implementado |
| `<spinner>` | `OSC 9938;<id>;<etiqueta>[;<estilo>] BEL` | indicador de carga de una línea; el frame lo avanza `vt_tick` (10 fps) sin lanzar procesos; estilos `braille` (por defecto), `line`, `blocks` y `pulse` | salida pura: el clic se consume sin efecto | implementado |
| `<menu>` | `OSC 9939;<id>;<etiqueta>;<item[=acción]~item2…>;<índice> BEL`; acción `menu\|<id>\|<índice>` | botón con desplegable flotante; cada ítem lleva su propia acción (sin `=`, usa la del menú) y la cabecera muestra la opción activa | clic abre; `1..N`, ↑/↓ y Enter eligen, Esc cancela | implementado |
| `<list>` | `OSC 9940;<id>;<título>;<item1\|item2…>;<índice>[;<filas>] BEL`; acciones `list\|<id>\|<índice>`, `listscroll\|<id>\|<delta>` | ListView multilínea: inserta filas reales bajo la cabecera (como `<details>`), con ventana de hasta 12 filas, scroll interno con rueda y cabecera con la selección | clic en una fila la selecciona y ejecuta la acción del elemento; la rueda consume el evento al llegar a un extremo | implementado |
| tema | `OSC 9930;<0..2> BEL`, acción `theme\|<n>` / `theme\|sel` | paleta real: auto, claro, oscuro | cambia los colores del render | implementado |
| estilo pendiente | `OSC 9932;<fg>;<bg>;<attrs> BEL`, `9932;reset` | colores y atributos de los elementos registrados después | salida pura | implementado |
| estilo por id | `OSC 9933;<id>;<fg>;<bg>;<attrs> BEL` | recolorea un elemento existente; id 0 = toast activo | salida pura | implementado |
| acción `style` | `style` + `id` + `fg` + `bg` + `attrs` (separados por `|`) | cambia el estilo en vivo desde un botón o acción encadenada | clic ejecuta la acción | implementado |
| acción genérica | `OSC 9929;<id>;<action> BEL` | asocia una acción a cualquier elemento | la ejecuta el clic | implementado |
| panel | `OSC 9927;<grupo> BEL` + acción `group\|<n>` | agrupa elementos en paneles; grupo 0 siempre visible | las pestañas cambian de panel | implementado |
| desplazamiento | `OSC 9935;<columna> BEL` | columna donde se dibujan los elementos registrados a continuación | salida pura; permite layouts de varias columnas | implementado |
| navegación | **↑/↓** dentro de un `<select>` | mueve la opción resaltada | Enter confirma, Esc cancela | implementado |
| foco teclado | **F6**, flechas/Tab, **Enter** | recorre los elementos visibles en orden visual | Enter activa; otra tecla vuelve a la shell | implementado |
| VideoView | acción `videoset\|<idx>\|<archivo>\|<fps>\|<columnas>\|<filas>[\|<nombre>]` + `videostage\|<image>\|<barra>\|<estado>` | clip = archivo de vídeo real (mp4/mkv/webm); el motor lanza `ffmpeg`, lee frames RGB24 y los publica en el `<image>` del stage; `ffprobe` aporta la duración; no hay frames pre-renderizados | `videopause`, `videonext`, `videoprev`, `videoseek\|<frames>`, `graphtoggle`; el stage se decodifica al doble de resolución de la rejilla (kitty la muestra nativa y unicode la muestrea a medios bloques); kitty reenvía cada frame con el mismo id de imagen; `scripts/markterm-video.py` reproduce un archivo y `markterm-demo-video.py` genera tres MP4; `q` cierra la vista si el script se lanzó como comando envuelto | implementado |

## Geometría, recursos y diagnóstico

La geometría efectiva es única: `vt_element_geometry()` devuelve `VtGeom`
(visible, ancla, top/left/cols/rows, dimensiones completas, altura real, rect
del fuente y lados recortados). La reserva, Kitty, Unicode, clipping,
scrollback, hit-testing, dump y resize la comparten. El mapeo del recorte es
proporcional al borde de celda (`hidden * W / full_cols`), sin asumir relación
píxel/celda; Kitty usa esa geometría (`src_x/y/w/h`) y solo reenvía cuando cambia.

Los elementos viven en arrays dinámicos que duplican capacidad desde 64 (sin
límite fijo). Los que salen del anillo de historial se marcan expulsados, se
desactivan y liberan píxeles; ocultarse por panel/pantalla alternativa no es
expulsión. El reloj solo se activa con animación visible (`vt_needs_tick`).
`MARKTERM_DIAG_GEOMETRY=1` añade `geometry` al dump JSON de cada elemento.

## Colores y estilo de cada elemento

`fg` y `bg` aceptan `#rrggbb` o un nombre de la paleta: `black`, `slate`,
`gray`, `silver`, `white`, `navy`, `red`, `crimson`, `coral`, `orange`,
`amber`, `gold`, `yellow`, `lime`, `green`, `emerald`, `teal`, `cyan`, `sky`,
`blue`, `indigo`, `violet`, `purple`, `magenta`, `pink`, `ink`. `-`, `default`
o una cadena vacía significan «no cambiar este canal». `attrs` admite
`bold`, `faint`/`dim`, `italic`, `underline`, `blink`, `reverse`, `strike` y
`none`, separados por comas, espacios o `+`.

Los tres canales son independientes: si solo se da `fg`, el fondo sigue
dependiendo del tema (`9930`). Los estilos se aplican a **todos** los tipos de
elemento —también al modal flotante y al toast—, y se heredan de la primera
OSC a los elementos registrados a continuación hasta un `9932;reset`. En
`<tabs>`, `<table>` y `<checkbox>`, el `bg` resalta la pestaña/fila/casilla
activa; en `<progress>`, el `fg` colorea la parte llena y atenúa el resto.

Desde Python, `scripts/markterm_style.py` ofrece `style()`,
`style_element()` y la paleta `THEMES` usada por las demos.

## Reglas para cualquier elemento nuevo

1. No capturar teclado salvo protocolo modal explícito y negociado.
2. El escape code se consume en el puente; nunca se reenvía al TTY real tal cual.
3. El overlay se ancla a `line_id`, no a fila, para sobrevivir al scrollback.
4. La interacción de ratón se reenvía al hijo como OSC propio vía `vt.reply`.
5. Cualquier componente gráfico usa `vt_element_geometry()` para reserva,
   render, clipping, interacción y dump; no reimplementa recortes.
6. No se asume límite fijo de componentes ni relación píxel/celda.
7. Todo elemento debe tener test unitario de parser y test E2E de render.
