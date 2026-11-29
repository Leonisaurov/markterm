# Elementos propuestos (registro de diseño)

Todos los elementos se registran con una secuencia OSC privada y se renderizan
como overlay anclado a un `line_id` estable. Ninguno modifica el modelo VT
subyacente; el terminal anfitrión sigue viendo ANSI corriente.

Estado: **todos implementados** (ronda `ebfdeb0` + commit de elementos). `✓` = implementado y cubierto por tests unitarios y E2E.

| Elemento | Escape | Semántica | Interacción | Prioridad |
|---|---|---|---|---|
| `<mark>` | `OSC 9901;<texto> BEL` | texto que se desplaza y reaparece | salida pura | implementado |
| limpiar | `OSC 9902 BEL` | borra marks/separadores | salida pura | implementado |
| `<hr>` | `OSC 9903 BEL` | línea blanca a todo lo ancho | salida pura | implementado |
| velocidad | `OSC 9904;<cps> BEL` | cps por defecto (1..60) | salida pura | implementado |
| `<a>` | `OSC 9905;<url>;<label> BEL` | run subrayado anclado a línea; emite `OSC 8` al host | clic → `OSC 52` al portapapeles; **no captura teclado** | 1 |
| `<progress>` | `OSC 9907;<id>;<0..100> BEL` (crea; id repetido → nueva barra), `OSC 9922;<id>;<0..100>` (actualiza por id), `OSC 9921;<0..100> BEL` (crea con id único) | barra reutilizando `VtMark`; ids de markterm ≥ 100000 no colisionan | salida pura, riesgo cero | 2 |
| `<button>` | `OSC 9908;<id>;<label> BEL`, `OSC 9909;<id>;<0/1> BEL` | región clicable; enable/disable | clic → `OSC 9910;<id>;click BEL` al hijo; **solo ratón**, Enter sigue a la shell | 3 |
| `<details>` | `OSC 9913;<id>;<summary>;<linea1~linea2…> BEL` | bloque plegable real: al expandir inserta líneas y desplaza el resto hacia abajo; al plegar lo revierte | clic cambia el estado | 4 |
| `<input>` / `<dialog>` | `OSC 9911/9912;<id>;<prompt> BEL` | modal flotante centrado, con borde y campo resaltado, que captura entrada hasta CR o ESC (cancela) | telón atenuado detrás; `OSC 9914;<id>;begin/end` abre/cierra; sin log por defecto (`MARKTERM_EVENTS=1` lo habilita); implementado | 5 |
| `<checkbox>` | `OSC 9915;<id>;<label>;<action>;<0/1> BEL` | casilla `[x]/[ ]` con etiqueta | clic conmuta y ejecuta su acción | implementado |
| `<select>` | `OSC 9916;<id>;<label>;<op1\|op2…>;<index> BEL` | valor en línea y menú flotante | clic abre; teclea `1..N` y Enter elige | implementado |
| `<tabs>` | `OSC 9917;<id>;<tab1\|tab2…>;<body1\|body2…>;<index> BEL` | pestañas con panel activo | clic cambia de panel y ejecuta acción | implementado |
| `<toast>` | `OSC 9918;<id>;<text>;<ticks> BEL` | notificación flotante abajo a la derecha | se autocierra al caducar (`vt_tick`) | implementado |
| `<table>` | `OSC 9919;<id>;<header>;<row>… BEL` | cabecera y filas en una línea | clic selecciona la fila siguiente | implementado |
| `<slider>` | `OSC 9920;<id>;<label>;<value>;<max> BEL` | barra con valor y etiqueta | clic en la barra ajusta y ejecuta acción | implementado |
| `<radio>` | `OSC 9923;<id>;<op1\|op2…>;<index> BEL` | grupo de opciones mutuamente excluyentes en línea | clic selecciona una | implementado |
| `<badge>` | `OSC 9925;<id>;<texto>;<action> BEL` | etiqueta resaltada | clic ejecuta acción | implementado |
| `<meter>` | `OSC 9928;<id>;<label>;<value>;<max> BEL` | medidor segmentado de solo lectura | clic muestra el valor | implementado |
| `<edittext>` | `OSC 9931;<id>;<label>;<valor>;<action> BEL` | campo de texto en línea; clic lo enfoca, Enter ejecuta su acción, Esc cancela | captura teclado solo mientras tiene el foco | implementado |
| tema | `OSC 9930;<0..2> BEL`, acción `theme\|<n>` / `theme\|sel` | paleta real: auto, claro, oscuro | cambia los colores del render | implementado |
| acción genérica | `OSC 9929;<id>;<action> BEL` | asocia una acción a cualquier elemento | la ejecuta el clic | implementado |
| panel | `OSC 9927;<grupo> BEL` + acción `group\|<n>` | agrupa elementos en paneles; grupo 0 siempre visible | las pestañas cambian de panel | implementado |
| navegación | **↑/↓** dentro de un `<select>` | mueve la opción resaltada | Enter confirma, Esc cancela | implementado |

## Reglas para cualquier elemento nuevo

1. No capturar teclado salvo protocolo modal explícito y negociado.
2. El escape code se consume en el puente; nunca se reenvía al TTY real tal cual.
3. El overlay se ancla a `line_id`, no a fila, para sobrevivir al scrollback.
4. La interacción de ratón se reenvía al hijo como OSC propio vía `vt.reply`.
5. Todo elemento debe tener test unitario de parser y test E2E de render.
