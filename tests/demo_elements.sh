#!/bin/sh
# Pinta todos los escape codes privados de markterm con pausas, y al final
# abre una shell dentro del puente para poder hacer clic y escribir.
set -u

paint() {
    printf '%b\n' "$1"
    sleep 0.5
}

printf 'markterm: demostracion de elementos (OSC privados)\n'

paint '\033]9904;8\007'                         # velocidad: 8 celdas/s
paint '\033]9901;Hola desde <mark>\007'         # <mark> desplazandose
paint '\033]9903\007'                           # <hr> blanco
paint '\033]9905;https://github.com/Leonisaurov/markterm;ENLACE markterm\007'
paint '\033]9907;1;65\007'                      # <progress> 65%
paint '\033]9908;2;Pulsa aqui\007'              # <button>
paint '\033]9913;3;Detalles;cuerpo oculto\007'  # <details> plegado
paint '\033]9911;4;Escribe algo: \007'          # <input> modal

printf 'Clic: boton, detalles o enlace | Escribe y Enter: envia | Esc: cancela\n'
printf '%s\n' '---------------------------------------------------------------'

exec "${SHELL:-/bin/sh}" -i
