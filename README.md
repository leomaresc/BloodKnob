# BloodKnob

Control de volumen **por aplicacion** con el knob de tu teclado en Windows 11, escrito en [Blood](https://github.com/anomalyco/blood) con un shim C minimo de Win32/WASAPI. Inspirado en [Jnob](https://github.com/jaehyper/Jnob), pero instalable, con ventana de configuracion y obsesion por el consumo: ejecutable nativo sin runtime (~1,4 MB en el spike Blood+ui+Win32 de esta maquina), cero CPU en reposo (el hook bloquea esperando eventos; solo despierta 1 vez/s para vigilar que el hook sigue instalado).

## Gestos

| Contexto | Giro | Tap | Doble tap | Pulsacion larga (1,5 s) |
|---|---|---|---|---|
| Fuera del menu | Volumen Master | Abre el menu de apps | — | Mutea Master |
| Menu abierto | Mueve la seleccion | Controla esa app | — | Mutea esa app |
| Modo control | Volumen de la app | (espera ventana doble-tap) | Vuelve al menu | Mutea la app |

Al primer tap **nunca** se mutea nada: el hook esta activo desde el arranque y traga VK_VOLUME_UP/DOWN/MUTE (175/174/173, reconfigurables en `config.json`). A diferencia de Jnob, el callback del hook solo encola el evento en <1 ms; enumerar sesiones WASAPI y dibujar ocurre en el hilo de servicio, asi que Windows nunca retira el hook por timeout.

## Instalacion

- **Instalador:** `BloodKnob-Setup-<version>.exe` (por usuario, sin admin; opcion de arranque con Windows).
- **Portable:** `BloodKnob-portable.zip` o el `BloodKnob.exe` suelto de Releases.

Sin firma digital: Windows mostrara el aviso de SmartScreen ("Mas informacion" -> "Ejecutar de todas formas") hasta que se firme.

## Configuracion

Doble clic en el icono de la bandeja, menu de la bandeja -> *Configuracion*, o `BloodKnob.exe --config`. Ajusta arranque con Windows, paso de volumen, tiempos (menu/pulsacion larga/doble tap) y tema. Se guarda en `%APPDATA%\BloodKnob\config.json`:

| Clave | Significado | Defecto |
|---|---|---|
| `vkUp` / `vkDown` / `vkPress` | VK que envia tu knob | 175 / 174 / 173 |
| `stepPermille` | Paso por detent (por-mille) | 20 |
| `menuIdleMs` | Inactividad antes de cerrar el menu | 3000 |
| `longPressMs` | Pulsacion larga = mute | 1500 |
| `doubleTapMs` | Ventana doble-tap | 350 |
| `theme` | Nombre del tema en `themes\` | `blood` |

### Temas propios

Copia cualquier JSON de `themes\` a `%APPDATA%\BloodKnob\themes\<nombre>.json`, cambia `theme` en la configuracion y reinicia el servicio. Formato:

```json
{ "name": "mio", "bg": "#F2090909", "fg": "#E3E1DD", "accent": "#FFFF4258", "selected": "#33FF4258" }
```

Colores en `#AARRGGBB` (o `#RRGGBB`). El tema `blood` reproduce la paleta de BloodLang (fondo `#090909`, tinta `#E3E1DD`, rojo `#FF4258`).

## Desarrollo

Requisitos: Blood 0.0.22 en PATH, Clang 16+ y `lld-link` (LLVM), Visual Studio Build Tools con carga de trabajo C++ (o el entorno LIB/INCLUDE que fija `build.ps1`).

```powershell
.\build.ps1 dist\BloodKnob.exe   # blood pkg lock + test + build
.\dist\BloodKnob.exe --config    # ventana de configuracion
```

Estructura: `main.blood` (logica, estados, config, UI) + `native/bloodknob_win.c` (hook LL, WASAPI, overlay layered, bandeja, autostart). Version fijada con `toolchain: "0.0.22"` en `package.blood`; Blood es pre-alpha sin compatibilidad hacia atras entre versiones.

## Licencia

MIT — ver [LICENSE](LICENSE).