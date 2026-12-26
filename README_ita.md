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
  <a href="README_deu.md">Deutsch</a> |
  <a href="README_fra.md">Français</a> |
  <b>Italiano</b> |
  <a href="README_jpn.md">日本語</a> |
  <a href="README_zho.md">简体中文</a> |
  <a href="README_por.md">Português</a>
</p>

**I motori di codifica di SYNWAVE, sviluppati dal progetto.**

<p align="center">
  <img src="https://img.shields.io/badge/License-GPL%203.0--or--later-D90429.svg" alt="GPL-3.0-or-later">
  <img src="https://img.shields.io/badge/Language-C%2B%2B20-5E656E.svg" alt="Language: C++20">
  <img src="https://img.shields.io/badge/Version-0.0.9-D90429.svg" alt="Version: 0.0.9">
  <img src="https://img.shields.io/badge/Maturity-functional-0B0B0D.svg" alt="Maturity: functional">
</p>

---

**Stato reale:** Questo repository è in una fase iniziale. È implementato solo quanto elencato sotto e nulla è stato eseguito su hardware SYNWAVE reale.

---

## 📋 In breve

| | |
|---|---|
| Versione | `0.0.9` |
| Maturità | Funzionante |
| Tecnologie | C++20 |
| Destinazione | Linux sul modulo di calcolo |
| Licenza | GPL-3.0-or-later |
| Test | 39 (`ctest`) |

## 📡 Che cos'è

I motori di codifica di SYNWAVE, sviluppati dal progetto.

SYNWAVE è un progetto di trasmettitore ed eccitatore digitale FM (87-108 MHz) e DAB (174-230 MHz) con uscita RF a basso livello per amplificatori esterni. Sono obiettivi di progetto, non valori misurati.

## 🧩 Architettura

<p align="center">
  <img src="images/architecture.svg" alt="Architettura" width="100%">
</p>

Riceve i campioni da SYNWAVE-MEDIA e consegna le trame a SYNWAVE-MUX. L'audio DAB+ può essere codificato dal proprio codificatore AAC LC o da uno esterno, e un multiplex può anche arrivare già codificato (ETI o EDI). Un processore audio multibanda per la FM è scritto come libreria ed è stato eseguito solo su un computer.

### Ambito del primo passo di laboratorio

Solo FM, una portante, nessun amplificatore di potenza. Il lavoro parte contemporaneamente dal percorso FM (audio stereo preparato per il composito) e da un modello di dati DAB+. SYNWAVE-MUX produce il composito FM e i dati RDS; questo repository si limita a codificare e preparare l'audio e la segnalazione dei servizi.

### Interfaccia codec collegabile

`include/synwave/codec.hpp` definisce come si collega un codec audio. SYNWAVE non collega né distribuisce codec di terzi: l'encoder AAC LC e HE-AAC di questo repository è proprio (`docs/CODEC_STAGES.md`, con la nota sui brevetti). L'interfaccia consente inoltre di collegare un codec scelto dall'utente, fornito a parte.

- `CodecConfig`: frequenza di campionamento PCM, canali (1 o 2), bit rate obiettivo (da 8 a 384 kbps) e campioni per canale in una trama (960 è la lunghezza della trama DAB+). `validate()` controlla gli intervalli.
- `PcmFrame`: una trama di valori in virgola mobile interleaved tra -1 e +1, esattamente `frame_samples * channels` valori.
- `AccessUnit`: i byte prodotti da un codec per una trama.
- `Codec` (astratto): `name()`, `test_only()`, `state()`, `configure()`, `encode()`, `flush()`, `reset()`. I metodi che possono fallire restituiscono una stringa vuota se tutto va bene, altrimenti il problema. Lo stato è `Unconfigured`, `Ready` o `Failed`; una codifica fallita lascia il codec in `Failed` senza aggiungere nulla, e solo `reset()` lo ripristina.
- `NullTestCodec` (`null-test`): non comprime. Ogni unità di accesso è la trama come PCM a 16 bit little-endian. Esiste solo per i test sull'host, dichiara `test_only()` e il catalogo lo rifiuta se `allow_test_codecs` non è attivo. Mai usarlo per trasmettere.
- `CodecCatalog`: crea un codec configurato per nome dalle fabbriche registrate al suo interno. Il nome `none` (predefinito) non crea nulla.
- `parse_codec_selection()`: legge il nome del codec, `allow_test_codecs` e i valori di `CodecConfig` da un testo di configurazione; vedi `docs/examples/codec.conf`. Tutti i valori sono nel file, nessuno nel codice.

Un plug-in implementa `Codec`, registra una fabbrica nel catalogo e si sceglie con `codec = <nome>`. L'encoder AAC di questo repository è offerto anche come plug-in di questo tipo, provato con test su PC; nulla di tutto ciò è stato eseguito su hardware SYNWAVE.

### Processore audio multibanda FM

`include/synwave/fm_processor.hpp` trasforma audio stereo pulito a 48 kHz in audio processato a 192 kHz con pre-enfasi, pronto per il generatore stereo di SYNWAVE-MUX: taglio dei bassi, rotatore di fase, controllo lento del livello con gate di silenzio, cinque bande con compressore e limitatore anticipato, pre-enfasi, clipper con correzione delle sovraelongazioni e un limitatore finale che non lascia passare campioni sopra il tetto configurato. Il ritardo è fisso (4,5 ms con le impostazioni predefinite). Il DAB+ non lo attraversa. È stato eseguito solo su un computer, sull'apparato nulla lo richiama ancora e nessuno ne ha giudicato il suono all'ascolto; vedi `docs/PROCESSOR.md`. Ogni banda può avere anche un proprio controllo lento del livello, spento per impostazione predefinita, e i compressori e limitatori di banda si possono spegnere.

### Supertrama audio DAB+

`include/synwave/dabplus_superframe.hpp` impacchetta le unità di accesso di 120 ms di audio nella supertrama di ETSI TS 102 563: l'intestazione (parametri audio, posizioni delle unità di accesso e codice Fire), ogni unità di accesso con il suo CRC e i byte di controllo Reed-Solomon RS(120, 110) con interleaving virtuale, 120 byte per ogni 8 kbit/s del sottocanale. Le unità di accesso devono sommare `au_payload_bytes()`, quindi un plug-in codec deve dimensionarle di conseguenza. `read_super_frame` controlla e spacchetta, senza correggere errori. Il costruttore prende le unità di accesso così come sono, quindi i dati associati al programma devono già esservi. Con l'encoder AAC di questo repository, il ricevitore software dablin lo ha decodificato in CI; non provato con un ricevitore radio.

### Dati associati al programma: etichetta dinamica e DL Plus

`include/synwave/dab_pad.hpp` invia un testo con l'audio: l'etichetta dinamica di ETSI EN 300 401 (punto 7.4) e il comando dei tag DL Plus di ETSI TS 102 980.

- `Inserter::set_message` riceve un'etichetta di al massimo 128 byte (UTF-8, o il repertorio EBU Latin con un byte per carattere) e fino a quattro tag DL Plus; `next_pad_field` restituisce i byte X-PAD e F-PAD della trama audio o unità di accesso successiva e ripete l'etichetta finché non cambia. `clear_display` chiede ai ricevitori di toglierla.
- L'etichetta viaggia in segmenti di 16 byte, ciascuno con il suo CRC, e per intero prima del suo comando DL Plus; i bit di commutazione e di collegamento seguono le modifiche. X-PAD corto e X-PAD a dimensione variabile, un sottocampo dati per campo.
- `data_stream_element` racchiude un campo PAD come primo elemento di un'unità di accesso DAB+ (ETSI TS 102 563, punto 5.4). Il plug-in codec deve lasciargli spazio, e il PAD di un'unità di accesso appartiene all'audio della successiva.
- Impostazioni ed etichetta vengono da un testo, vedi `docs/examples/pad.conf`.

Non fatto: più di un sottocampo dati per campo e la segnalazione dell'applicazione nel FIC, che spetta al multiplexer. Il testo è stato riletto in CI con il ricevitore software di SYNWAVE-TOOLS, non con un ricevitore radio.

### Ingressi audio, EDI e dati del programma

`include/synwave/stream_input.hpp` fornisce l'audio al servizio: un file in ciclo, PCM grezzo su TCP, RTP con L16 o L24, AES67 descritto da un file SDP, una scheda audio (anche USB) tramite ALSA, un flusso HTTP di tipo Icecast o un programma dell'utente. Una sorgente con orologio proprio viene ricampionata su quello del servizio, VU meter (picco, RMS, picco mantenuto, saturazione) e silenzio sono segnalati e nessun decodificatore di audio compresso è incluso. Il multiplatore è alimentato con EDI su TCP o UDP, con PFT e Reed-Solomon se si vuole. L'etichetta dinamica può alternare il titolo a messaggi dell'emittente e le immagini arrivano da una cartella sorvegliata. I dettagli sono in `docs/RUNNING.md`. Accetta anche una pipeline GStreamer (`gst:`), tutto ciò che VLC riproduce (`vlc:`) e un client JACK (`jack:`), tramite i programmi di quei progetti; nessuno è incluso né collegato.

### Modi dei canali: matrice di supporto

| Modo | AAC LC / HE-AAC (DAB+) | HE-AAC v2 (DAB+) | Layer II (DAB) |
|---|---|---|---|
| `mono` | sì | no | sì |
| `stereo` | sì | no | sì |
| `joint_stereo` | sì | no | sì |
| `dual_mono` | no | no | sì |
| `parametric_stereo` | no | sì | no |

`channel_mode` sceglie il modo (`auto` di fabbrica); una combinazione che non si può codificare viene rifiutata con il motivo. Il DAB+ accetta 48000 o 32000 campioni al secondo, Layer II 48000 o 24000. Gli ingressi da 3 a 8 canali possono essere ridotti a stereo (disattivato di fabbrica). MPEG Surround non è implementato. `docs/SUPPORT_MATRIX.md` elenca ogni bit rate, decodificato con un decodificatore non nostro.

## 🔧 Cosa c'è oggi

- Ingresso audio: PCM interleaved (16 bit, 24 bit, virgola mobile a 32 bit; da 1 a 8 canali) convertito in valori in virgola mobile, con le frequenze di campionamento ammesse lette da un testo di configurazione.
- Percorso FM: pre-enfasi di 50 us (predefinita) o 75 us, o nessuna, che lavora a 96 kHz o più; l'audio a un'altra frequenza va prima ricampionato.
- DAB+: un modello di dati di ensemble, servizi, componenti e testo dell'etichetta dinamica, con validazione e lettore di testo, l'impacchettamento di unità di accesso già codificate in supertrame audio e l'etichetta dinamica con tag DL Plus come dati associati al programma. Codifica audio in AAC LC, HE-AAC e HE-AAC v2, e in MPEG Layer II per il DAB classico.
- Un processore audio multibanda per la FM (ingresso a 48 kHz, uscita a 192 kHz), come libreria provata con segnali sintetici.
- Un codificatore AAC LC proprio codifica l'audio per il DAB+ (`source = aac` nel servizio, a 48 kHz). L'AAC LC è pensato per circa 96 kbit/s e oltre in stereo, l'HE-AAC (SBR, disattivato di fabbrica, sempre usato a 48 kbit/s e meno) per circa 32-80 kbit/s e l'HE-AAC v2 (stereo parametrico, disattivato di fabbrica) per circa 24-48 kbit/s; è stato controllato con decodificatori software, non a orecchio né con un ricevitore. L'AAC può richiedere una licenza di brevetto (`docs/CODEC_STAGES.md`).
- Un servizio esegue entrambi i percorsi: supertrame DAB+ con audio muto o da un codificatore esterno scelto dall'utente, con etichetta dinamica e slideshow, su file o come EDI su TCP.
- `synwave-dabframes` impacchetta un file di unità di accesso, trattate come byte opachi, in supertrame DAB+ per SYNWAVE-MUX e le controlla; c'è anche uno strato di trame per l'audio DAB classico (MPEG Layer II). Nessuno dei due codifica audio. Può anche inserire in quelle supertrame l'etichetta dinamica e la presentazione MOT (non provato con un ricevitore).

Tutte le impostazioni vengono da testi di configurazione, vedi `docs/examples/`. Tutto gira su un host con dati sintetici; nulla è ancora stato eseguito su hardware SYNWAVE.
- Ingressi dal vivo (schede audio ALSA e USB, AES67 e RTP) con compensazione della deriva dell'orologio, livelli e rilevamento del silenzio; uscita EDI su TCP e UDP; verificati in CI con altri programmi sull'indirizzo di loopback, non con apparati reali.
- AAC LC e HE-AAC usano per impostazione predefinita un secondo modello psicoacustico (`psy_model = improved`; `classic` mantiene il primo). Si avvicina all'originale più del primo ed è ancora più lontano dei codificatori di riferimento.

## 📊 Stato del progetto

| Voce | Stato |
|---|---|
| Struttura, test e CI | 🟡 |
| Funzioni | 🟡 |
| Validazione su hardware reale | 🔴 |

🟡 avviato, 💡 previsto, 🔴 non fatto.

## 📂 Struttura del repository

```text
SYNWAVE-ENCODER/
├── .github/
│       # Flussi di lavoro e modelli
├── docs/
│       # Documentazione e sorgenti delle figure
├── images/
│       # Banner, icona e figure
├── include/
│       # Header pubblici
├── tests/
│       # Test
├── tools/
│       # Strumenti e validatore
├── README.md, README_deu.md, README_fra.md, README_ita.md
│   README_jpn.md, README_por.md, README_spa.md, README_zho.md
│       # Questo documento in otto lingue
├── CODE_OF_CONDUCT.md, CONTRIBUTING.md, SECURITY.md
│   SUPPORT.md
│       # Contributi, condotta, sicurezza e supporto
├── .gitattributes, .gitignore
│       # Impostazioni Git
├── CMakeLists.txt
│       # Configurazione di build
├── build-test.bat, build-test.sh, build.bat, build.sh
│   test.bat, test.sh
│       # Avviatori per compilare, provare ed eseguire
├── CHANGELOG.md
│       # Cronologia delle modifiche
├── LICENSE
│       # Testo della licenza
└── synwave.project.json
        # Manifesto del progetto
```

<p align="center">
  <img src="images/repository-structure.svg" alt="Struttura del repository" width="100%">
</p>

## 🚀 Primi passi

Controllate il repository, poi compilate e provate. Le compilazioni vengono eseguite anche su GitHub Actions.

```bash
python tools/synwave_ci_validate.py
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

## 🛡️ Sicurezza

Nulla trasmette per impostazione predefinita. Armare è distinto dal configurare, l'inibizione RF hardware indipendente ha l'ultima parola e un dato scaduto o mancante è sconosciuto, mai valido. Trasmettere richiede una licenza nella maggior parte dei paesi.

## 🔗 Repository collegati

**SYNWAVE** è formato da repository indipendenti. Ognuno ha la sua versione, i suoi test e il suo README; questa è l'intera famiglia:

* **[SYNWAVE-CORE](https://github.com/JuanenRac/SYNWAVE-CORE)** - Il modello comune di SYNWAVE: i contratti e le definizioni su cui si basano gli altri repository.
* **[SYNWAVE-DOCS](https://github.com/JuanenRac/SYNWAVE-DOCS)** - La documentazione pubblica di SYNWAVE e gli strumenti che disegnano il marchio e scrivono i README di tutti i repository.
* **[SYNWAVE-SERVER](https://github.com/JuanenRac/SYNWAVE-SERVER)** - Il server di SYNWAVE: il punto unico con cui parlano i client per API, stato e orchestrazione.
* **[SYNWAVE-STUDIO](https://github.com/JuanenRac/SYNWAVE-STUDIO)** - L'applicazione web per configurare e usare SYNWAVE da un computer.
* **[SYNWAVE-HMI](https://github.com/JuanenRac/SYNWAVE-HMI)** - La console locale dell'apparato, su un display touch ESP32-P4.
* **[SYNWAVE-HMI-NETWORK](https://github.com/JuanenRac/SYNWAVE-HMI-NETWORK)** - Un pannello autonomo per il banco o la parete: uno schermo touch ESP32-P4 da 10,1 pollici che funziona da solo e raggiunge il server via Ethernet o Wi-Fi.
* **[SYNWAVE-ANDROID](https://github.com/JuanenRac/SYNWAVE-ANDROID)** - L'app Android per supervisionare e controllare SYNWAVE da telefono o tablet.
* **[SYNWAVE-IOS](https://github.com/JuanenRac/SYNWAVE-IOS)** - L'app per iPhone per supervisionare e controllare SYNWAVE, adattamento di quella Android.
* **[SYNWAVE-WATCH-ANDROID](https://github.com/JuanenRac/SYNWAVE-WATCH-ANDROID)** - L'app Wear OS per avvisi e un breve riepilogo dello stato al polso.
* **[SYNWAVE-MEDIA](https://github.com/JuanenRac/SYNWAVE-MEDIA)** - Acquisizione dei contenuti: sorgenti, buffer, ricampionamento e metadati prima della codifica.
* **SYNWAVE-ENCODER** (questo repository) - I motori di codifica di SYNWAVE, sviluppati dal progetto.
* **[SYNWAVE-MUX](https://github.com/JuanenRac/SYNWAVE-MUX)** - Multiplazione secondo lo standard di diffusione, per FM e DAB.
* **[SYNWAVE-BROADCAST](https://github.com/JuanenRac/SYNWAVE-BROADCAST)** - Pianificazione e coordinamento dei servizi in onda: profili, continuità e failover.
* **[SYNWAVE-CONTROL](https://github.com/JuanenRac/SYNWAVE-CONTROL)** - Il confine tra i servizi e l'hardware: astrazione, driver e supervisione.
* **[SYNWAVE-FPGA](https://github.com/JuanenRac/SYNWAVE-FPGA)** - Il progetto FPGA: la parte in tempo reale del percorso del segnale e le sue protezioni hardware.
* **[SYNWAVE-RF](https://github.com/JuanenRac/SYNWAVE-RF)** - Controllo RF: profili, permesso di trasmissione, dati di calibrazione e telemetria.
* **[SYNWAVE-RF-ANALYZER](https://github.com/JuanenRac/SYNWAVE-RF-ANALYZER)** - Acquisizione e misura su un campione accoppiato del segnale in uscita.
* **[SYNWAVE-HARDWARE](https://github.com/JuanenRac/SYNWAVE-HARDWARE)** - I file di progetto della scheda carrier: convertitori, clock, RF a basso livello e interblocco.
* **[SYNWAVE-PA](https://github.com/JuanenRac/SYNWAVE-PA)** - Il progetto di stadi di potenza FM e DAB separati, con filtri e raffreddamento.
* **[SYNWAVE-POWER](https://github.com/JuanenRac/SYNWAVE-POWER)** - Il progetto di alimentatori, distribuzione in continua, protezioni e sequenza di accensione.
* **[SYNWAVE-FIRMWARE](https://github.com/JuanenRac/SYNWAVE-FIRMWARE)** - Il firmware dei controllori nei moduli: stadi di potenza, alimentatori e supervisore ausiliario.
* **[SYNWAVE-OS](https://github.com/JuanenRac/SYNWAVE-OS)** - L'immagine Linux del modulo di calcolo, con servizi, aggiornamenti e ripristino.
* **[SYNWAVE-INFRA](https://github.com/JuanenRac/SYNWAVE-INFRA)** - Distribuzione: pacchetti, firma, elenchi dei componenti, installazione e ripristino.
* **[SYNWAVE-TOOLS](https://github.com/JuanenRac/SYNWAVE-TOOLS)** - Strumenti di sviluppo: validatori, diagnostica, analisi dei log e ausili da laboratorio.
* **[SYNWAVE-TEST](https://github.com/JuanenRac/SYNWAVE-TEST)** - Simulatori, vettori di conformità e banchi di prova per tutto l'ecosistema.
* **[SYNWAVE-SDK](https://github.com/JuanenRac/SYNWAVE-SDK)** - Librerie client per i programmi che usano l'API pubblica di SYNWAVE.
* **[SYNWAVE-UPDATER](https://github.com/JuanenRac/SYNWAVE-UPDATER)** - Trova, installa e aggiorna i repository SYNWAVE su un computer, un progetto alla volta, da riga di comando o da una finestra in otto lingue.

## 👤 Autore

**JuanenRac (Electro Hobby 3D)** · electrohobby3d@gmail.com

## 📄 Licenza

Vedi [LICENSE](LICENSE) (GPL-3.0-or-later).
