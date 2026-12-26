<!-- =============================================================================
SYNWAVE-ENCODER
Copyright (C) JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
GPL-3.0-or-later - see LICENSE
============================================================================= -->

<p align="center">
  <img src="images/SYNWAVE_BANNER.svg" alt="SYNWAVE-ENCODER banner" width="100%">
</p>

# SYNWAVE-ENCODER

<p align="center">
  <a href="README.md">English</a> |
  <b>Español</b> |
  <a href="README_deu.md">Deutsch</a> |
  <a href="README_fra.md">Français</a> |
  <a href="README_ita.md">Italiano</a> |
  <a href="README_jpn.md">日本語</a> |
  <a href="README_zho.md">简体中文</a> |
  <a href="README_por.md">Português</a>
</p>

**Los motores de codificación de SYNWAVE, desarrollados por el proyecto.**

<p align="center">
  <img src="https://img.shields.io/badge/License-GPL%203.0--or--later-D90429.svg" alt="GPL-3.0-or-later">
  <img src="https://img.shields.io/badge/Language-C%2B%2B20-5E656E.svg" alt="Language: C++20">
  <img src="https://img.shields.io/badge/Version-0.0.9-D90429.svg" alt="Version: 0.0.9">
  <img src="https://img.shields.io/badge/Maturity-functional-0B0B0D.svg" alt="Maturity: functional">
</p>

---

**Estado real:** Este repositorio está en una fase inicial. Solo está implementado lo que se indica abajo y nada se ha probado en hardware real de SYNWAVE.

---

## 📋 De un vistazo

| | |
|---|---|
| Versión | `0.0.9` |
| Madurez | Funcional |
| Tecnología | C++20 |
| Destino | Linux en el módulo de cómputo |
| Licencia | GPL-3.0-or-later |
| Pruebas | 39 (`ctest`) |

## 📡 Qué es

Los motores de codificación de SYNWAVE, desarrollados por el proyecto.

SYNWAVE es un proyecto de transmisor y excitador digital FM (87-108 MHz) y DAB (174-230 MHz) con salida RF de bajo nivel para amplificadores externos. Son objetivos de diseño, no cifras medidas.

## 🧩 Arquitectura

<p align="center">
  <img src="images/architecture.svg" alt="Arquitectura" width="100%">
</p>

Toma las muestras de SYNWAVE-MEDIA y entrega las tramas a SYNWAVE-MUX. El audio DAB+ lo puede codificar su propio codificador AAC LC o uno externo, y el múltiplex también puede llegar ya codificado (ETI o EDI). Hay escrito un procesador de audio multibanda para FM, como biblioteca, que solo se ha ejecutado en un ordenador.

### Alcance del primer paso de laboratorio

Solo FM, una portadora, sin amplificador de potencia. El trabajo empieza a la vez por el camino FM (audio estéreo preparado para el compuesto) y por un modelo de datos DAB+. SYNWAVE-MUX hace el compuesto FM y los datos RDS; este repositorio solo codifica y prepara el audio y la señalización de servicios.

### Interfaz de códec enchufable

`include/synwave/codec.hpp` define cómo se conecta un códec de audio. SYNWAVE no enlaza ni distribuye ningún códec de terceros: el codificador AAC LC y HE-AAC de este repositorio es propio (`docs/CODEC_STAGES.md`, con la nota de patentes). La interfaz permite además enchufar un códec elegido por el usuario, suministrado aparte.

- `CodecConfig`: frecuencia de muestreo PCM, canales (1 o 2), tasa de bits objetivo (de 8 a 384 kbps) y muestras por canal en una trama (960 es la longitud de trama DAB+). `validate()` comprueba los rangos.
- `PcmFrame`: una trama de flotantes entrelazados entre -1 y +1, exactamente `frame_samples * channels` valores.
- `AccessUnit`: los bytes que un códec produjo para una trama.
- `Codec` (abstracto): `name()`, `test_only()`, `state()`, `configure()`, `encode()`, `flush()`, `reset()`. Los métodos que pueden fallar devuelven una cadena vacía si todo va bien y el problema en otro caso. El estado es `Unconfigured`, `Ready` o `Failed`; una codificación fallida deja el códec en `Failed` sin añadir nada, y solo `reset()` lo recupera.
- `NullTestCodec` (`null-test`): no comprime. Cada unidad de acceso es la trama como PCM de 16 bits little-endian. Existe solo para pruebas en el equipo anfitrión, declara `test_only()` y el catálogo lo rechaza salvo que `allow_test_codecs` esté activo. No debe usarse nunca para transmitir.
- `CodecCatalog`: crea un códec configurado por nombre a partir de las fábricas registradas en él. El nombre `none` (el predeterminado) no crea nada.
- `parse_codec_selection()`: lee el nombre del códec, `allow_test_codecs` y los valores de `CodecConfig` de un texto de configuración; véase `docs/examples/codec.conf`. Todos los valores están en el fichero, ninguno en el código.

Un complemento implementa `Codec`, registra una fábrica en el catálogo y se elige con `codec = <nombre>`. El codificador AAC de este repositorio se ofrece también como complemento de este tipo, probado con pruebas en el PC; nada de esto se ha ejecutado en hardware SYNWAVE.

### Procesador de audio multibanda para FM

`include/synwave/fm_processor.hpp` convierte audio estéreo limpio a 48 kHz en audio procesado a 192 kHz con preénfasis, listo para el generador estéreo de SYNWAVE-MUX: corte de graves, rotador de fase, control lento de nivel con puerta de silencio, cinco bandas con compresor y limitador anticipativo, preénfasis, recortador con corrección de sobreimpulsos y un limitador final que no deja pasar ninguna muestra por encima del techo configurado. El retardo es fijo (4,5 ms con los ajustes por defecto). El DAB+ no pasa por él. Solo se ha ejecutado en un ordenador, todavía no lo usa nada en el equipo y nadie ha juzgado su sonido de oído; véase `docs/PROCESSOR.md`. Cada banda puede tener además un control de nivel lento propio, apagado por defecto, y los compresores y limitadores de banda se pueden apagar.

### Supertrama de audio DAB+

`include/synwave/dabplus_superframe.hpp` empaqueta las unidades de acceso de 120 ms de audio en la supertrama de ETSI TS 102 563: la cabecera (parámetros de audio, posiciones de las unidades de acceso y código Fire), cada unidad de acceso con su CRC y los bytes de comprobación Reed-Solomon RS(120, 110) con entrelazado virtual, 120 bytes por cada 8 kbit/s del subcanal. Las unidades de acceso deben sumar `au_payload_bytes()`, así que un códec enchufable tiene que dimensionarlas. `read_super_frame` comprueba y desempaqueta, y no corrige errores. El constructor toma las unidades de acceso tal cual, así que los datos asociados al programa ya deben ir en ellas. Con el codificador AAC de este repositorio, el receptor por software dablin lo ha decodificado en CI; no se ha probado con un receptor de radio.

### Datos asociados al programa: etiqueta dinámica y DL Plus

`include/synwave/dab_pad.hpp` envía un texto con el audio: la etiqueta dinámica de ETSI EN 300 401 (apartado 7.4) y la orden de marcas DL Plus de ETSI TS 102 980.

- `Inserter::set_message` recibe una etiqueta de hasta 128 bytes (UTF-8, o el repertorio EBU Latin con un byte por carácter) y hasta cuatro marcas DL Plus; `next_pad_field` devuelve los bytes X-PAD y F-PAD de la siguiente trama de audio o unidad de acceso y repite la etiqueta hasta que cambie. `clear_display` pide a los receptores que la quiten.
- La etiqueta va en segmentos de 16 bytes, cada uno con su CRC, y completa antes de su orden DL Plus; los bits de alternancia y enlace siguen los cambios. X-PAD corto y X-PAD de tamaño variable, un subcampo de datos por campo.
- `data_stream_element` envuelve un campo PAD como primer elemento de una unidad de acceso DAB+ (ETSI TS 102 563, apartado 5.4). El códec enchufable debe dejarle sitio, y el PAD de una unidad de acceso pertenece al audio de la siguiente.
- Los ajustes y la etiqueta salen de un texto, véase `docs/examples/pad.conf`.

Sin hacer: más de un subcampo de datos por campo y la señalización de la aplicación en el FIC, que corresponde al multiplexor. La etiqueta se ha leído en CI con el receptor por software de SYNWAVE-TOOLS, no con un receptor de radio.

### Entradas de audio, EDI y datos del programa

`include/synwave/stream_input.hpp` da el audio al servicio: un fichero en bucle, PCM sin comprimir por TCP, RTP con L16 o L24, AES67 descrito por un fichero SDP, una tarjeta de sonido (también USB) por ALSA, un flujo HTTP de tipo Icecast o un programa del usuario. Una fuente con reloj propio se remuestrea al del servicio, se informan los vúmetros (pico, RMS, pico retenido, saturación) y el silencio, y no se incluye ningún decodificador de audio comprimido. El multiplexor se alimenta con EDI por TCP o UDP, con PFT y Reed-Solomon si se quiere. La etiqueta dinámica puede alternar el título con mensajes de la emisora y las diapositivas salen de una carpeta vigilada. Los detalles están en `docs/RUNNING.md`. Admite además una tubería de GStreamer (`gst:`), cualquier cosa que reproduzca VLC (`vlc:`) y un cliente JACK (`jack:`), a través de los programas de esos proyectos; ninguno va incluido ni enlazado.

### Modos de canal: matriz de soporte

| Modo | AAC LC / HE-AAC (DAB+) | HE-AAC v2 (DAB+) | Layer II (DAB) |
|---|---|---|---|
| `mono` | sí | no | sí |
| `stereo` | sí | no | sí |
| `joint_stereo` | sí | no | sí |
| `dual_mono` | no | no | sí |
| `parametric_stereo` | no | sí | no |

`channel_mode` elige el modo (`auto` por defecto); una combinación que no se puede codificar se rechaza con su motivo. DAB+ admite 48000 o 32000 muestras por segundo, y Layer II 48000 o 24000. Las entradas de 3 a 8 canales se pueden mezclar a estéreo (desactivado por defecto). MPEG Surround no está implementado. `docs/SUPPORT_MATRIX.md` recoge cada tasa de bits, decodificada con un decodificador que no es nuestro.

## 🔧 Qué hay hoy

- Entrada de audio: PCM entrelazado (16 bits, 24 bits, 32 bits en coma flotante; de 1 a 8 canales) convertido a flotantes, con las frecuencias de muestreo admitidas tomadas de un texto de configuración.
- Camino FM: preénfasis de 50 us (por defecto) o 75 us, o ninguno, que trabaja a 96 kHz o más; el audio con otra frecuencia debe remuestrearse antes.
- DAB+: un modelo de datos de múltiplex, servicios, componentes y texto de etiqueta dinámica, con validación y lector de texto, el empaquetado de unidades de acceso ya codificadas en supertramas de audio y la etiqueta dinámica con marcas DL Plus como datos asociados al programa. Codificación de audio en AAC LC, HE-AAC y HE-AAC v2, y en MPEG Layer II para el DAB clásico.
- Un procesador de audio multibanda para FM (entrada a 48 kHz, salida a 192 kHz), como biblioteca probada con señales sintéticas.
- Un codificador AAC LC propio codifica el audio para DAB+ (`source = aac` en el servicio, a 48 kHz). El AAC LC está pensado para unos 96 kbit/s o más en estéreo; el HE-AAC (SBR, desactivado por defecto, usado siempre a 48 kbit/s o menos), para unos 32 a 80 kbit/s, y el HE-AAC v2 (estéreo paramétrico, desactivado por defecto), para unos 24 a 48 kbit/s; se ha comprobado con decodificadores por software, no de oído ni con un receptor. AAC puede requerir una licencia de patentes (`docs/CODEC_STAGES.md`).
- Un servicio ejecuta las dos vías: supertramas DAB+ con audio en silencio o de un codificador externo elegido por el usuario, con etiqueta dinámica y diapositivas, a un fichero o como EDI por TCP.
- `synwave-dabframes` empaqueta un fichero de unidades de acceso, tratadas como bytes opacos, en supertramas DAB+ para SYNWAVE-MUX y las comprueba; hay además una capa de tramas para el audio DAB clásico (MPEG Layer II). Ninguno codifica audio. También puede meter la etiqueta dinámica y el pase de diapositivas MOT en esas supertramas (sin probar con un receptor).

Todos los ajustes salen de textos de configuración, véase `docs/examples/`. Todo se ejecuta en un equipo anfitrión con datos sintéticos; nada se ha ejecutado en hardware SYNWAVE.
- Entradas en directo (tarjetas de sonido ALSA y USB, AES67 y RTP) con compensación de la deriva de reloj, niveles y detección de silencio; salida EDI por TCP y UDP; comprobadas en CI con otros programas por la dirección de bucle, no con equipos reales.
- AAC LC y HE-AAC usan de serie un segundo modelo psicoacústico (`psy_model = improved`; `classic` conserva el primero). Se acerca más al original que el primero y aún queda más lejos que los codificadores de referencia.

## 📊 Estado del proyecto

| Elemento | Estado |
|---|---|
| Estructura, pruebas y CI | 🟡 |
| Funciones | 🟡 |
| Validación en hardware real | 🔴 |

🟡 empezado, 💡 previsto, 🔴 sin hacer.

## 📂 Estructura del repositorio

```text
SYNWAVE-ENCODER/
├── .github/
│       # Flujos de trabajo y plantillas
├── docs/
│       # Documentación y fuentes de las figuras
├── images/
│       # Banner, icono y figuras
├── include/
│       # Cabeceras públicas
├── tests/
│       # Pruebas
├── tools/
│       # Herramientas y validador del repositorio
├── README.md, README_deu.md, README_fra.md, README_ita.md
│   README_jpn.md, README_por.md, README_spa.md, README_zho.md
│       # Este documento en ocho idiomas
├── CODE_OF_CONDUCT.md, CONTRIBUTING.md, SECURITY.md
│   SUPPORT.md
│       # Contribución, conducta, seguridad y soporte
├── .gitattributes, .gitignore
│       # Ajustes de Git
├── CMakeLists.txt
│       # Configuración de compilación
├── build-test.bat, build-test.sh, build.bat, build.sh
│   test.bat, test.sh
│       # Lanzadores para compilar, probar y ejecutar
├── CHANGELOG.md
│       # Historial de cambios
├── LICENSE
│       # Texto de la licencia
└── synwave.project.json
        # Manifiesto del proyecto
```

<p align="center">
  <img src="images/repository-structure.svg" alt="Estructura del repositorio" width="100%">
</p>

## 🚀 Primeros pasos

Comprueba el repositorio y después compílalo y pruébalo. Las compilaciones se ejecutan además en GitHub Actions.

```bash
python tools/synwave_ci_validate.py
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

## 🛡️ Seguridad

Nada transmite por defecto. Armar es distinto de configurar, la inhibición de RF por hardware, independiente, tiene la última palabra y un dato caducado o ausente es desconocido, nunca correcto. Transmitir requiere licencia en la mayoría de países.

## 🔗 Repositorios relacionados

**SYNWAVE** está formado por repositorios independientes. Cada uno tiene su versión, sus pruebas y su README; esta es la familia completa:

* **[SYNWAVE-CORE](https://github.com/JuanenRac/SYNWAVE-CORE)** - El modelo común de SYNWAVE: los contratos y definiciones sobre los que se construyen los demás repositorios.
* **[SYNWAVE-DOCS](https://github.com/JuanenRac/SYNWAVE-DOCS)** - La documentación pública de SYNWAVE y las herramientas que dibujan la marca y escriben los README de todos los repositorios.
* **[SYNWAVE-SERVER](https://github.com/JuanenRac/SYNWAVE-SERVER)** - El servidor de SYNWAVE: el punto único con el que hablan los clientes para la API, el estado y la orquestación.
* **[SYNWAVE-STUDIO](https://github.com/JuanenRac/SYNWAVE-STUDIO)** - La aplicación web para configurar y operar SYNWAVE desde un ordenador.
* **[SYNWAVE-HMI](https://github.com/JuanenRac/SYNWAVE-HMI)** - La consola local del equipo, en una pantalla táctil ESP32-P4.
* **[SYNWAVE-HMI-NETWORK](https://github.com/JuanenRac/SYNWAVE-HMI-NETWORK)** - Un panel independiente para el banco o la pared: una pantalla táctil ESP32-P4 de 10,1 pulgadas que funciona sola y llega al servidor por Ethernet o Wi-Fi.
* **[SYNWAVE-ANDROID](https://github.com/JuanenRac/SYNWAVE-ANDROID)** - La aplicación Android para supervisar y controlar SYNWAVE desde un móvil o una tableta.
* **[SYNWAVE-IOS](https://github.com/JuanenRac/SYNWAVE-IOS)** - La aplicación para iPhone para supervisar y controlar SYNWAVE, adaptación de la de Android.
* **[SYNWAVE-WATCH-ANDROID](https://github.com/JuanenRac/SYNWAVE-WATCH-ANDROID)** - La aplicación Wear OS para alertas y un resumen breve del estado en la muñeca.
* **[SYNWAVE-MEDIA](https://github.com/JuanenRac/SYNWAVE-MEDIA)** - Ingesta de medios: fuentes, búferes, remuestreo y metadatos antes de codificar.
* **SYNWAVE-ENCODER** (este repositorio) - Los motores de codificación de SYNWAVE, desarrollados por el proyecto.
* **[SYNWAVE-MUX](https://github.com/JuanenRac/SYNWAVE-MUX)** - Multiplexación según cada estándar de difusión, para FM y DAB.
* **[SYNWAVE-BROADCAST](https://github.com/JuanenRac/SYNWAVE-BROADCAST)** - Planificación y coordinación de los servicios en emisión: perfiles, continuidad y conmutación por fallo.
* **[SYNWAVE-CONTROL](https://github.com/JuanenRac/SYNWAVE-CONTROL)** - La frontera entre los servicios y el hardware: abstracción, controladores y supervisión.
* **[SYNWAVE-FPGA](https://github.com/JuanenRac/SYNWAVE-FPGA)** - El diseño de la FPGA: la parte de tiempo real del camino de la señal y sus protecciones en hardware.
* **[SYNWAVE-RF](https://github.com/JuanenRac/SYNWAVE-RF)** - Control de RF: perfiles, permiso para transmitir, datos de calibración y telemetría.
* **[SYNWAVE-RF-ANALYZER](https://github.com/JuanenRac/SYNWAVE-RF-ANALYZER)** - Adquisición y medida sobre una muestra acoplada de la señal de salida.
* **[SYNWAVE-HARDWARE](https://github.com/JuanenRac/SYNWAVE-HARDWARE)** - Los ficheros de diseño de la placa portadora: conversores, relojes, RF de bajo nivel y enclavamiento.
* **[SYNWAVE-PA](https://github.com/JuanenRac/SYNWAVE-PA)** - El diseño de las etapas de potencia FM y DAB por separado, con sus filtros y refrigeración.
* **[SYNWAVE-POWER](https://github.com/JuanenRac/SYNWAVE-POWER)** - El diseño de las fuentes, la distribución en continua, las protecciones y el orden de encendido.
* **[SYNWAVE-FIRMWARE](https://github.com/JuanenRac/SYNWAVE-FIRMWARE)** - El firmware de los controladores de los módulos: etapas de potencia, fuentes y supervisor auxiliar.
* **[SYNWAVE-OS](https://github.com/JuanenRac/SYNWAVE-OS)** - La imagen Linux del módulo de cómputo, con sus servicios, actualización y recuperación.
* **[SYNWAVE-INFRA](https://github.com/JuanenRac/SYNWAVE-INFRA)** - Entrega: empaquetado, firma, listas de componentes, despliegue y vuelta atrás.
* **[SYNWAVE-TOOLS](https://github.com/JuanenRac/SYNWAVE-TOOLS)** - Herramientas de desarrollo: validadores, diagnóstico, análisis de registros y ayudas de laboratorio.
* **[SYNWAVE-TEST](https://github.com/JuanenRac/SYNWAVE-TEST)** - Simuladores, vectores de conformidad y bancos de prueba para todo el ecosistema.
* **[SYNWAVE-SDK](https://github.com/JuanenRac/SYNWAVE-SDK)** - Librerías cliente para programas que usan la API pública de SYNWAVE.
* **[SYNWAVE-UPDATER](https://github.com/JuanenRac/SYNWAVE-UPDATER)** - Busca, instala y actualiza los repositorios de SYNWAVE en un ordenador, un proyecto cada vez, desde la línea de comandos o una ventana en ocho idiomas.

## 👤 Autor

**JuanenRac (Electro Hobby 3D)** · electrohobby3d@gmail.com

## 📄 Licencia

Consulte [LICENSE](LICENSE) (GPL-3.0-or-later).
