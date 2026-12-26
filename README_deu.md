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
  <a href="README_spa.md">Español</a> |
  <b>Deutsch</b> |
  <a href="README_fra.md">Français</a> |
  <a href="README_ita.md">Italiano</a> |
  <a href="README_jpn.md">日本語</a> |
  <a href="README_zho.md">简体中文</a> |
  <a href="README_por.md">Português</a>
</p>

**Die projekteigenen Codierungs-Engines von SYNWAVE.**

<p align="center">
  <img src="https://img.shields.io/badge/License-GPL%203.0--or--later-D90429.svg" alt="GPL-3.0-or-later">
  <img src="https://img.shields.io/badge/Language-C%2B%2B20-5E656E.svg" alt="Language: C++20">
  <img src="https://img.shields.io/badge/Version-0.0.9-D90429.svg" alt="Version: 0.0.9">
  <img src="https://img.shields.io/badge/Maturity-functional-0B0B0D.svg" alt="Maturity: functional">
</p>

---

**Ehrlicher Stand:** Dieses Repository ist in einer frühen Phase. Umgesetzt ist nur, was unten aufgeführt ist, und nichts lief auf echter SYNWAVE-Hardware.

---

## 📋 Auf einen Blick

| | |
|---|---|
| Version | `0.0.9` |
| Reifegrad | Funktionsfähig |
| Technik | C++20 |
| Ziel | Linux auf dem Rechenmodul |
| Lizenz | GPL-3.0-or-later |
| Tests | 39 (`ctest`) |

## 📡 Worum es geht

Die projekteigenen Codierungs-Engines von SYNWAVE.

SYNWAVE ist ein Projekt für einen digitalen FM- (87-108 MHz) und DAB-Sender und -Steuersender (174-230 MHz) mit HF-Kleinsignalausgang für externe Verstärker. Es sind Entwurfsziele, keine Messwerte.

## 🧩 Architektur

<p align="center">
  <img src="images/architecture.svg" alt="Architektur" width="100%">
</p>

Es übernimmt Samples von SYNWAVE-MEDIA und übergibt Frames an SYNWAVE-MUX. DAB+-Audio kann der eigene AAC-LC-Encoder oder ein externer Encoder codieren, und ein Multiplex kann auch bereits kodiert ankommen (ETI oder EDI). Ein Multiband-Audioprozessor für FM ist als Bibliothek geschrieben und bisher nur auf einem Computer gelaufen.

### Umfang des ersten Laborschritts

Nur FM, ein Träger, kein Leistungsverstärker. Die Arbeit beginnt gleichzeitig beim FM-Pfad (für das Composite aufbereitetes Stereo-Audio) und bei einem DAB+-Datenmodell. SYNWAVE-MUX erzeugt das FM-Composite und die RDS-Daten; dieses Repository codiert und bereitet nur Audio und Dienstsignalisierung auf.

### Einsteckbare Codec-Schnittstelle

`include/synwave/codec.hpp` legt fest, wie ein Audio-Codec angebunden wird. SYNWAVE linkt und liefert keinen fremden Codec: der AAC-LC- und HE-AAC-Encoder dieses Repositorys ist selbst geschrieben (`docs/CODEC_STAGES.md`, mit dem Patenthinweis). Über die Schnittstelle kann außerdem ein selbst gewählter, getrennt bereitgestellter Codec eingesteckt werden.

- `CodecConfig`: PCM-Abtastrate, Kanäle (1 oder 2), Zielbitrate (8 bis 384 kbps) und Samples pro Kanal in einem Frame (960 ist die DAB+-Framelänge). `validate()` prüft die Bereiche.
- `PcmFrame`: ein Frame verschachtelter Gleitkommawerte zwischen -1 und +1, genau `frame_samples * channels` Werte.
- `AccessUnit`: die Bytes, die ein Codec für einen Frame erzeugt hat.
- `Codec` (abstrakt): `name()`, `test_only()`, `state()`, `configure()`, `encode()`, `flush()`, `reset()`. Methoden, die scheitern können, liefern bei Erfolg eine leere Zeichenkette, sonst das Problem. Der Zustand ist `Unconfigured`, `Ready` oder `Failed`; eine fehlgeschlagene Codierung lässt den Codec auf `Failed` und hängt nichts an, nur `reset()` bringt ihn zurück.
- `NullTestCodec` (`null-test`): komprimiert nicht. Jede Access Unit ist der Frame als 16-Bit-Little-Endian-PCM. Er existiert nur für Host-Tests, meldet `test_only()` und wird vom Katalog abgelehnt, solange `allow_test_codecs` nicht eingeschaltet ist. Niemals zum Senden verwenden.
- `CodecCatalog`: erzeugt einen konfigurierten Codec per Name aus den darin registrierten Fabriken. Der Name `none` (Standard) erzeugt nichts.
- `parse_codec_selection()`: liest Codec-Namen, `allow_test_codecs` und die `CodecConfig`-Werte aus einem Konfigurationstext; siehe `docs/examples/codec.conf`. Alle Werte stehen in der Datei, keiner im Code.

Ein Plug-in implementiert `Codec`, registriert eine Fabrik im Katalog und wird mit `codec = <Name>` gewählt. Der AAC-Encoder dieses Repositorys steht auch als solches Plug-in bereit, mit Tests am PC erprobt; nichts davon ist auf SYNWAVE-Hardware gelaufen.

### Multiband-Audioprozessor für FM

`include/synwave/fm_processor.hpp` macht aus sauberem Stereo-Audio mit 48 kHz bearbeitetes Audio mit 192 kHz und Preemphasis, bereit für den Stereogenerator von SYNWAVE-MUX: Tiefensperre, Phasenrotator, langsame Pegelregelung mit Stille-Gate, fünf Bänder mit Kompressor und vorausschauendem Limiter, Preemphasis, Clipper mit Überschwingerkorrektur und ein Endlimiter, der kein Sample über die eingestellte Obergrenze lässt. Die Verzögerung ist fest (4,5 ms mit den Standardwerten). DAB+ läuft nicht hindurch. Er ist nur auf einem Computer gelaufen, auf dem Gerät ruft ihn noch nichts auf, und niemand hat seinen Klang nach Gehör beurteilt; siehe `docs/PROCESSOR.md`. Jedes Band kann zusätzlich eine eigene langsame Pegelregelung bekommen (ab Werk aus), und die Bandkompressoren und -begrenzer lassen sich abschalten.

### DAB+-Audio-Superframe

`include/synwave/dabplus_superframe.hpp` verpackt die Access Units von 120 ms Audio in den Superframe nach ETSI TS 102 563: den Kopf (Audioparameter, Positionen der Access Units und Fire-Code), jede Access Unit mit ihrer CRC und die Reed-Solomon-Prüfbytes RS(120, 110) mit virtueller Verschachtelung, 120 Bytes je 8 kbit/s des Subkanals. Die Access Units müssen zusammen `au_payload_bytes()` ergeben, ein Codec-Plug-in muss sie also passend bemessen. `read_super_frame` prüft und entpackt, korrigiert aber keine Fehler. Der Aufbau übernimmt die Access Units unverändert, programmbegleitende Daten müssen also schon darin stehen. Mit dem AAC-Encoder dieses Repositorys hat der Software-Empfänger dablin es in der CI decodiert; nicht mit einem Funkempfänger erprobt.

### Programmbegleitende Daten: dynamisches Label und DL Plus

`include/synwave/dab_pad.hpp` sendet einen Text mit dem Audio: das dynamische Label nach ETSI EN 300 401 (Abschnitt 7.4) und den DL-Plus-Befehl nach ETSI TS 102 980.

- `Inserter::set_message` nimmt ein Label von bis zu 128 Bytes (UTF-8 oder das EBU-Latin-Repertoire mit einem Byte je Zeichen) und bis zu vier DL-Plus-Tags; `next_pad_field` liefert die X-PAD- und F-PAD-Bytes des nächsten Audioframes bzw. der nächsten Access Unit und wiederholt das Label, bis es sich ändert. `clear_display` fordert die Empfänger auf, es zu entfernen.
- Das Label wird in Segmenten von 16 Bytes mit je eigener CRC gesendet, vollständig vor seinem DL-Plus-Befehl; Toggle- und Link-Bits folgen den Änderungen. Kurzes X-PAD und X-PAD variabler Größe, ein Datenunterfeld je Feld.
- `data_stream_element` verpackt ein PAD-Feld als erstes Element einer DAB+-Access-Unit (ETSI TS 102 563, Abschnitt 5.4). Das Codec-Plug-in muss dafür Platz lassen, und das PAD einer Access Unit gehört zum Audio der nächsten.
- Einstellungen und Label kommen aus einem Text, siehe `docs/examples/pad.conf`.

Nicht umgesetzt: mehr als ein Datenunterfeld je Feld und die Signalisierung der Anwendung im FIC, die zum Multiplexer gehört. Der Text wurde in der CI mit dem Software-Empfänger von SYNWAVE-TOOLS zurückgelesen, nicht mit einem Funkempfänger.

### Audioeingänge, EDI und Programmdaten

`include/synwave/stream_input.hpp` liefert dem Dienst das Audio: eine Datei in Schleife, unkomprimiertes PCM über TCP, RTP mit L16 oder L24, AES67 nach einer SDP-Datei, eine Soundkarte (auch USB) über ALSA, ein HTTP-Stream nach Icecast-Art oder ein Programm des Nutzers. Eine Quelle mit eigenem Takt wird auf den des Dienstes umgetastet, Aussteuerungsanzeigen (Spitze, RMS, gehaltene Spitze, Übersteuerung) und Stille werden gemeldet, und ein Decoder für komprimiertes Audio ist nicht enthalten. Der Multiplexer wird mit EDI über TCP oder UDP versorgt, auf Wunsch mit PFT und Reed-Solomon. Das dynamische Label kann zwischen Titel und Sendermeldungen wechseln, die Bilder kommen aus einem überwachten Ordner. Einzelheiten in `docs/RUNNING.md`. Außerdem nimmt er eine GStreamer-Pipeline (`gst:`), alles, was VLC abspielt (`vlc:`), und einen JACK-Client (`jack:`) an, über die Programme dieser Projekte; keines davon ist enthalten oder gelinkt.

### Kanalmodi: Unterstützungsmatrix

| Modus | AAC LC / HE-AAC (DAB+) | HE-AAC v2 (DAB+) | Layer II (DAB) |
|---|---|---|---|
| `mono` | ja | nein | ja |
| `stereo` | ja | nein | ja |
| `joint_stereo` | ja | nein | ja |
| `dual_mono` | nein | nein | ja |
| `parametric_stereo` | nein | ja | nein |

`channel_mode` wählt den Modus (ab Werk `auto`); eine Kombination, die nicht codiert werden kann, wird mit Begründung abgelehnt. DAB+ nimmt 48000 oder 32000 Abtastwerte pro Sekunde, Layer II 48000 oder 24000. Eingänge mit 3 bis 8 Kanälen lassen sich auf Stereo heruntermischen (ab Werk aus). MPEG Surround ist nicht umgesetzt. `docs/SUPPORT_MATRIX.md` führt jede Bitrate auf, jeweils mit einem fremden Decoder decodiert.

## 🔧 Was heute vorhanden ist

- Audioeingang: verschachteltes PCM (16 Bit, 24 Bit, 32 Bit Gleitkomma; 1 bis 8 Kanäle), in Gleitkommawerte umgewandelt; die zulässigen Abtastraten stammen aus einem Konfigurationstext.
- FM-Pfad: Preemphasis von 50 us (Standard) oder 75 us oder keine, arbeitet bei 96 kHz oder mehr; Audio mit anderer Rate muss vorher neu abgetastet werden.
- DAB+: ein Datenmodell aus Ensemble, Diensten, Komponenten und dynamischem Labeltext, mit Validierung und Textleser, das Verpacken bereits codierter Access Units in Audio-Superframes und das dynamische Label mit DL-Plus-Tags als programmbegleitende Daten. Audiocodierung in AAC LC, HE-AAC und HE-AAC v2 sowie in MPEG Layer II für klassisches DAB.
- Ein Multiband-Audioprozessor für FM (48 kHz Eingang, 192 kHz Ausgang) als Bibliothek, mit synthetischen Signalen erprobt.
- Ein eigener AAC-LC-Encoder codiert Audio für DAB+ (`source = aac` im Dienst, mit 48 kHz). AAC LC ist für etwa 96 kbit/s und mehr in Stereo gedacht, HE-AAC (SBR, ab Werk aus, bei 48 kbit/s und darunter immer verwendet) für etwa 32 bis 80 kbit/s und HE-AAC v2 (parametrisches Stereo, ab Werk aus) für etwa 24 bis 48 kbit/s; geprüft wurde mit Software-Decodern, nicht nach Gehör oder mit einem Empfänger. AAC kann eine Patentlizenz erfordern (`docs/CODEC_STAGES.md`).
- Ein Dienst betreibt beide Wege: DAB+-Superframes mit stummem Audio oder aus einem vom Benutzer gewählten externen Encoder, mit Dynamic Label und Slideshow, in eine Datei oder als EDI über TCP.
- `synwave-dabframes` packt eine Datei mit Access Units, als undurchsichtige Bytes behandelt, in DAB+-Superframes für SYNWAVE-MUX und prüft sie; außerdem gibt es eine Rahmenschicht für klassisches DAB-Audio (MPEG Layer II). Keines codiert Audio. Es kann außerdem das dynamische Label und die MOT-Diashow in diese Superframes einsetzen (nicht mit einem Empfänger erprobt).

Alle Einstellungen kommen aus Konfigurationstexten, siehe `docs/examples/`. Alles läuft auf einem Host mit synthetischen Daten; auf SYNWAVE-Hardware ist noch nichts gelaufen.
- Live-Eingänge (ALSA- und USB-Soundkarten, AES67 und RTP) mit Ausgleich der Taktabweichung, Pegeln und Stilleerkennung; EDI-Ausgabe über TCP und UDP; in der CI mit anderen Programmen über die Loopback-Adresse geprüft, nicht mit echten Geräten.
- AAC LC und HE-AAC verwenden standardmäßig ein zweites psychoakustisches Modell (`psy_model = improved`; `classic` behält das erste). Es kommt der Quelle näher als das erste, liegt aber noch weiter von ihr entfernt als die Referenzencoder.

## 📊 Projektstatus

| Punkt | Stand |
|---|---|
| Struktur, Tests und CI | 🟡 |
| Funktionen | 🟡 |
| Prüfung auf echter Hardware | 🔴 |

🟡 begonnen, 💡 geplant, 🔴 nicht erfolgt.

## 📂 Aufbau des Repositorys

```text
SYNWAVE-ENCODER/
├── .github/
│       # Workflows und Vorlagen
├── docs/
│       # Dokumentation und Grafikquellen
├── images/
│       # Banner, Symbol und Grafiken
├── include/
│       # Öffentliche Header
├── tests/
│       # Tests
├── tools/
│       # Werkzeuge und Prüfskript
├── README.md, README_deu.md, README_fra.md, README_ita.md
│   README_jpn.md, README_por.md, README_spa.md, README_zho.md
│       # Dieses Dokument in acht Sprachen
├── CODE_OF_CONDUCT.md, CONTRIBUTING.md, SECURITY.md
│   SUPPORT.md
│       # Mitarbeit, Verhalten, Sicherheit und Support
├── .gitattributes, .gitignore
│       # Git-Einstellungen
├── CMakeLists.txt
│       # Build-Konfiguration
├── build-test.bat, build-test.sh, build.bat, build.sh
│   test.bat, test.sh
│       # Startskripte für Bauen, Testen und Ausführen
├── CHANGELOG.md
│       # Änderungsverlauf
├── LICENSE
│       # Lizenztext
└── synwave.project.json
        # Projektmanifest
```

<p align="center">
  <img src="images/repository-structure.svg" alt="Aufbau des Repositorys" width="100%">
</p>

## 🚀 Erste Schritte

Prüfen Sie das Repository, dann bauen und testen Sie es. Builds laufen auch in GitHub Actions.

```bash
python tools/synwave_ci_validate.py
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

## 🛡️ Sicherheit

Standardmäßig wird nichts gesendet. Scharfschalten ist vom Konfigurieren getrennt, die unabhängige Hardware-HF-Sperre hat das letzte Wort, und ein veralteter oder fehlender Wert ist unbekannt, nie gültig. Senden erfordert in den meisten Ländern eine Lizenz.

## 🔗 Verwandte Repositorys

**SYNWAVE** besteht aus unabhängigen Repositorys. Jedes hat seine eigene Version, eigene Tests und ein eigenes README; das ist die ganze Familie:

* **[SYNWAVE-CORE](https://github.com/JuanenRac/SYNWAVE-CORE)** - Das gemeinsame Modell von SYNWAVE: die Verträge und Definitionen, auf denen die anderen Repositorys aufbauen.
* **[SYNWAVE-DOCS](https://github.com/JuanenRac/SYNWAVE-DOCS)** - Die öffentliche Dokumentation von SYNWAVE und die Werkzeuge, die die Marke zeichnen und die README-Dateien aller Repositorys schreiben.
* **[SYNWAVE-SERVER](https://github.com/JuanenRac/SYNWAVE-SERVER)** - Der Server von SYNWAVE: der einzige Ansprechpunkt der Clients für API, Zustand und Orchestrierung.
* **[SYNWAVE-STUDIO](https://github.com/JuanenRac/SYNWAVE-STUDIO)** - Die Webanwendung, um SYNWAVE von einem Computer aus zu konfigurieren und zu bedienen.
* **[SYNWAVE-HMI](https://github.com/JuanenRac/SYNWAVE-HMI)** - Die lokale Bedienkonsole des Geräts auf einem ESP32-P4-Touchdisplay.
* **[SYNWAVE-HMI-NETWORK](https://github.com/JuanenRac/SYNWAVE-HMI-NETWORK)** - Ein eigenständiges Bedienpult für Werkbank oder Wand: ein 10,1-Zoll-Touchbildschirm mit ESP32-P4, der für sich allein arbeitet und den Server über Ethernet oder WLAN erreicht.
* **[SYNWAVE-ANDROID](https://github.com/JuanenRac/SYNWAVE-ANDROID)** - Die Android-App, um SYNWAVE vom Telefon oder Tablet aus zu überwachen und zu steuern.
* **[SYNWAVE-IOS](https://github.com/JuanenRac/SYNWAVE-IOS)** - Die iPhone-App, um SYNWAVE zu überwachen und zu steuern, eine Portierung der Android-App.
* **[SYNWAVE-WATCH-ANDROID](https://github.com/JuanenRac/SYNWAVE-WATCH-ANDROID)** - Die Wear-OS-App für Warnungen und eine kurze Statusübersicht am Handgelenk.
* **[SYNWAVE-MEDIA](https://github.com/JuanenRac/SYNWAVE-MEDIA)** - Medieneingang: Quellen, Puffer, Resampling und Metadaten vor der Codierung.
* **SYNWAVE-ENCODER** (dieses Repository) - Die projekteigenen Codierungs-Engines von SYNWAVE.
* **[SYNWAVE-MUX](https://github.com/JuanenRac/SYNWAVE-MUX)** - Multiplexing je nach Rundfunkstandard, für FM und DAB.
* **[SYNWAVE-BROADCAST](https://github.com/JuanenRac/SYNWAVE-BROADCAST)** - Planung und Koordination der ausgestrahlten Dienste: Profile, Kontinuität und Ausfallumschaltung.
* **[SYNWAVE-CONTROL](https://github.com/JuanenRac/SYNWAVE-CONTROL)** - Die Grenze zwischen Diensten und Hardware: Abstraktion, Treiber und Überwachung.
* **[SYNWAVE-FPGA](https://github.com/JuanenRac/SYNWAVE-FPGA)** - Das FPGA-Design: der Echtzeitteil des Signalwegs und seine Schutzlogik.
* **[SYNWAVE-RF](https://github.com/JuanenRac/SYNWAVE-RF)** - HF-Steuerung: Profile, Sendefreigabe, Kalibrierdaten und Telemetrie.
* **[SYNWAVE-RF-ANALYZER](https://github.com/JuanenRac/SYNWAVE-RF-ANALYZER)** - Erfassung und Messung an einer ausgekoppelten Probe des Ausgangssignals.
* **[SYNWAVE-HARDWARE](https://github.com/JuanenRac/SYNWAVE-HARDWARE)** - Die Entwurfsdateien der Trägerplatine: Wandler, Takte, HF-Kleinsignal und Verriegelung.
* **[SYNWAVE-PA](https://github.com/JuanenRac/SYNWAVE-PA)** - Der Entwurf getrennter FM- und DAB-Endstufen mit Filtern und Kühlung.
* **[SYNWAVE-POWER](https://github.com/JuanenRac/SYNWAVE-POWER)** - Der Entwurf von Stromversorgung, Gleichstromverteilung, Schutz und Einschaltreihenfolge.
* **[SYNWAVE-FIRMWARE](https://github.com/JuanenRac/SYNWAVE-FIRMWARE)** - Die Firmware der Controller in den Modulen: Endstufenpaletten, Netzteile und Hilfsüberwachung.
* **[SYNWAVE-OS](https://github.com/JuanenRac/SYNWAVE-OS)** - Das Linux-Abbild des Rechenmoduls mit Diensten, Aktualisierung und Wiederherstellung.
* **[SYNWAVE-INFRA](https://github.com/JuanenRac/SYNWAVE-INFRA)** - Auslieferung: Paketierung, Signierung, Komponentenlisten, Bereitstellung und Rücknahme.
* **[SYNWAVE-TOOLS](https://github.com/JuanenRac/SYNWAVE-TOOLS)** - Entwicklerwerkzeuge: Prüfer, Diagnose, Protokollanalyse und Laborhilfen.
* **[SYNWAVE-TEST](https://github.com/JuanenRac/SYNWAVE-TEST)** - Simulatoren, Konformitätsvektoren und Prüfstände für das gesamte Ökosystem.
* **[SYNWAVE-SDK](https://github.com/JuanenRac/SYNWAVE-SDK)** - Client-Bibliotheken für Programme, die die öffentliche API von SYNWAVE nutzen.
* **[SYNWAVE-UPDATER](https://github.com/JuanenRac/SYNWAVE-UPDATER)** - Findet, installiert und aktualisiert die SYNWAVE-Repositorys auf einem Rechner, Projekt für Projekt, per Kommandozeile oder in einem Fenster in acht Sprachen.

## 👤 Autor

**JuanenRac (Electro Hobby 3D)** · electrohobby3d@gmail.com

## 📄 Lizenz

Siehe [LICENSE](LICENSE) (GPL-3.0-or-later).
