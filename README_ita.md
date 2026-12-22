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
  <img src="https://img.shields.io/badge/Version-0.0.2-D90429.svg" alt="Version: 0.0.2">
  <img src="https://img.shields.io/badge/Maturity-scaffolding-0B0B0D.svg" alt="Maturity: scaffolding">
</p>

---

**Stato reale:** Questo repository è uno scheletro. Non è implementato nulla oltre a quanto elencato sotto e nulla è stato eseguito su hardware SYNWAVE reale.

---

## 📋 In breve

| | |
|---|---|
| Versione | `0.0.2` |
| Maturità | Scheletro |
| Tecnologie | C++20 |
| Destinazione | Linux sul modulo di calcolo |
| Licenza | GPL-3.0-or-later |

## 📡 Che cos'è

I motori di codifica di SYNWAVE, sviluppati dal progetto.

SYNWAVE è un progetto di trasmettitore ed eccitatore digitale FM (87-108 MHz) e DAB (174-230 MHz) con uscita RF a basso livello per amplificatori esterni. Sono obiettivi di progetto, non valori misurati.

## 🧩 Architettura

<p align="center">
  <img src="images/architecture.svg" alt="Architettura" width="100%">
</p>

Riceve i campioni da SYNWAVE-MEDIA e consegna le trame a SYNWAVE-MUX. L'apparato non include alcun codec DAB+: il multiplex DAB arriva già codificato (ETI o EDI) e ogni utente può aggiungere un codificatore DAB+. La prima versione deve avere un processore audio multibanda completo per la FM, non ancora scritto.

### Ambito del primo passo di laboratorio

Solo FM, una portante, nessun amplificatore di potenza. Il lavoro parte contemporaneamente dal percorso FM (audio stereo preparato per il composito) e da un modello di dati DAB+. SYNWAVE-MUX produce il composito FM e i dati RDS; questo repository si limita a codificare e preparare l'audio e la segnalazione dei servizi.

### Interfaccia codec collegabile

`include/synwave/codec.hpp` definisce come si collega un codec audio. SYNWAVE non include, collega né distribuisce alcun codec audio reale: l'audio DAB+ richiede HE-AAC, e ogni encoder aperto per esso ha condizioni di licenza o brevetto incompatibili con la GPL di questo progetto. L'interfaccia permette di scrivere e collaudare senza di esso l'assemblaggio delle trame DAB+ (SYNWAVE-MUX costruisce FIC, MSC ed ensemble) e consente all'utente di collegare un codec a sua scelta, fornito a parte e mai aggiunto a questo repository.

- `CodecConfig`: frequenza di campionamento PCM, canali (1 o 2), bit rate obiettivo (da 8 a 384 kbps) e campioni per canale in una trama (960 è la lunghezza della trama DAB+). `validate()` controlla gli intervalli.
- `PcmFrame`: una trama di valori in virgola mobile interleaved tra -1 e +1, esattamente `frame_samples * channels` valori.
- `AccessUnit`: i byte prodotti da un codec per una trama.
- `Codec` (astratto): `name()`, `test_only()`, `state()`, `configure()`, `encode()`, `flush()`, `reset()`. I metodi che possono fallire restituiscono una stringa vuota se tutto va bene, altrimenti il problema. Lo stato è `Unconfigured`, `Ready` o `Failed`; una codifica fallita lascia il codec in `Failed` senza aggiungere nulla, e solo `reset()` lo ripristina.
- `NullTestCodec` (`null-test`): non comprime. Ogni unità di accesso è la trama come PCM a 16 bit little-endian. Esiste solo per i test sull'host, dichiara `test_only()` e il catalogo lo rifiuta se `allow_test_codecs` non è attivo. Mai usarlo per trasmettere.
- `CodecCatalog`: crea un codec configurato per nome dalle fabbriche registrate al suo interno. Il nome `none` (predefinito) non crea nulla.
- `parse_codec_selection()`: legge il nome del codec, `allow_test_codecs` e i valori di `CodecConfig` da un testo di configurazione; vedi `docs/examples/codec.conf`. Tutti i valori sono nel file, nessuno nel codice.

Un plug-in implementa `Codec`, registra una fabbrica nel catalogo e si sceglie con `codec = <nome>`. Nulla di tutto ciò è stato eseguito con un codec reale né su hardware SYNWAVE.

## 🔧 Cosa c'è oggi

- Ingresso audio: PCM interleaved (16 bit, 24 bit, virgola mobile a 32 bit; mono o stereo) convertito in valori in virgola mobile, con le frequenze di campionamento ammesse lette da un testo di configurazione.
- Percorso FM: pre-enfasi di 50 us (predefinita) o 75 us, o nessuna, che lavora a 96 kHz o più; l'audio a un'altra frequenza va prima ricampionato.
- DAB+: un modello di dati di ensemble, servizi, componenti e testo dell'etichetta dinamica, con validazione e lettore di testo. Nessuna codifica DAB+.
- Un registro dei codec in C++ che segnala che non ce n'è ancora nessuno, e l'interfaccia codec collegabile descritta sopra. Non esiste alcun codec audio reale.

Tutte le impostazioni vengono da testi di configurazione, vedi `docs/examples/`. Tutto gira su un host con dati sintetici; nulla è ancora stato eseguito su hardware SYNWAVE.

## 📊 Stato del progetto

| Voce | Stato |
|---|---|
| Scheletro, test e CI | 🟡 |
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
* **[SYNWAVE-ANDROID](https://github.com/JuanenRac/SYNWAVE-ANDROID)** - L'app Android per supervisionare e controllare SYNWAVE da telefono o tablet.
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
