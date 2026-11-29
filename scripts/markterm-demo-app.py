#!/usr/bin/env python3
"""markterm Studio: una app completa hecha solo con elementos de markterm.

Cada bloque pertenece a un panel (9927). Las pestañas cambian de panel sin
scripts escuchando: todos los eventos los gestiona markterm. Todos los
controles tienen una acción real, asignada con 9929 cuando el elemento no
lleva acción en su propia OSC.
"""
import os

from markterm_osc import emit, require_markterm

require_markterm()


def line(payload):
    os.write(1, b"\n")
    emit(payload)


# --- Cabecera y navegación: siempre visibles (grupo 0) -----------------------
line("9901;   m a r k t e r m   S T U D I O   ")
line("9903")
line("9917;1;Tareas|Ajustes|Estado;;0")
line("9929;1;badge|30|Tareas")
line("9903")

# --- Panel 1: Tareas --------------------------------------------------------
line("9927;1")
line("9915;1;Instalar;meteradd|5|34+toast|Instalado|40;1")
line("9915;2;Probar elementos;meteradd|5|33+toast|Probado|40;0")
line("9915;3;Leer documentos;meteradd|5|33+toast|Documentos|40;0")
line("9928;5;Progreso;0;100")
line("9931;8;Nueva tarea;;toast|Tarea anadida|50")
line("9908;6;+ Tarea;details|20|Nueva tarea|creada+toast|Tarea creada|60")
line("9919;7;Tarea|Estado;Instalar|hecho;Probar|pendiente;Docs|pendiente")
line("9929;7;toast|Fila seleccionada|40")
line("9903")

# --- Panel 2: Ajustes -------------------------------------------------------
line("9927;2")
line("9920;10;Volumen;50;100")
line("9920;11;Brillo;80;100")
# El índice de la opción coincide con el tema: 0 auto, 1 claro, 2 oscuro.
line("9916;12;Tema;Auto|Claro|Oscuro;0")
line("9929;12;theme|sel+toast|Tema aplicado|40")
line("9923;13;Tamano;Pequeno|Mediano|Grande;1")
line("9929;13;toast|Tamano actualizado|40")
line("9915;14;Notificaciones;toast|Avisos activados|40;1")
line("9925;15;Sin guardar;toast|Config guardada|60")
line("9908;16;Aplicar;badge|15|Guardado!+toast|Config guardada|60")
line("9903")

# --- Panel 3: Estado --------------------------------------------------------
line("9927;3")
line("9928;20;CPU;35;100")
line("9929;20;toast|CPU consultada|40")
line("9928;21;MEM;72;100")
line("9929;21;toast|MEM consultada|40")
line("9928;22;RED;18;100")
line("9929;22;toast|RED consultada|40")
line("9908;23;Refrescar;meter|20|60+meter|21|80+meter|22|40+toast|Estado actualizado|60")
line("9913;24;Detalles del sistema;nucleo correcto~memoria estable~red activa")
line("9905;https://github.com/Leonisaurov/markterm;Repo")
line("9903")

# --- Pie: siempre visible ---------------------------------------------------
line("9927;0")
line("9925;30;LISTO;toast|Listo para usar|40")

os.write(1, b"\n")
print("markterm Studio: pestañas, flechas en diálogos, EditText y tema real.",
      flush=True)
