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
  <b>Français</b> |
  <a href="README_ita.md">Italiano</a> |
  <a href="README_jpn.md">日本語</a> |
  <a href="README_zho.md">简体中文</a> |
  <a href="README_por.md">Português</a>
</p>

**Les moteurs d'encodage de SYNWAVE, développés par le projet.**

<p align="center">
  <img src="https://img.shields.io/badge/License-GPL%203.0--or--later-D90429.svg" alt="GPL-3.0-or-later">
  <img src="https://img.shields.io/badge/Language-C%2B%2B20-5E656E.svg" alt="Language: C++20">
  <img src="https://img.shields.io/badge/Version-0.0.9-D90429.svg" alt="Version: 0.0.9">
  <img src="https://img.shields.io/badge/Maturity-functional-0B0B0D.svg" alt="Maturity: functional">
</p>

---

**État réel:** Ce dépôt en est à ses débuts. Seul ce qui est indiqué ci-dessous est implémenté, et rien n'a fonctionné sur du matériel SYNWAVE réel.

---

## 📋 En un coup d'œil

| | |
|---|---|
| Version | `0.0.9` |
| Maturité | Fonctionnel |
| Technologies | C++20 |
| Cible | Linux sur le module de calcul |
| Licence | GPL-3.0-or-later |
| Tests | 39 (`ctest`) |

## 📡 De quoi il s'agit

Les moteurs d'encodage de SYNWAVE, développés par le projet.

SYNWAVE est un projet d'émetteur-excitateur numérique FM (87-108 MHz) et DAB (174-230 MHz) avec une sortie RF bas niveau pour amplificateurs externes. Ce sont des objectifs de conception, non des mesures.

## 🧩 Architecture

<p align="center">
  <img src="images/architecture.svg" alt="Architecture" width="100%">
</p>

Il reçoit les échantillons de SYNWAVE-MEDIA et remet les trames à SYNWAVE-MUX. L'audio DAB+ peut être codé par son propre encodeur AAC LC ou par un encodeur externe, et un multiplex peut aussi arriver déjà codé (ETI ou EDI). Un processeur audio multibande pour la FM est écrit sous forme de bibliothèque et n'a tourné que sur un ordinateur.

### Périmètre de la première étape de laboratoire

FM seulement, une porteuse, pas d'amplificateur de puissance. Le travail commence en même temps par le chemin FM (audio stéréo préparé pour le composite) et par un modèle de données DAB+. SYNWAVE-MUX fabrique le composite FM et les données RDS ; ce dépôt ne fait que coder et préparer l'audio et la signalisation des services.

### Interface de codec enfichable

`include/synwave/codec.hpp` définit comment un codec audio se branche. SYNWAVE ne lie ni ne distribue aucun codec de tiers : l'encodeur AAC LC et HE-AAC de ce dépôt est le sien (`docs/CODEC_STAGES.md`, avec la note sur les brevets). L'interface permet aussi de brancher un codec au choix de l'utilisateur, fourni à part.

- `CodecConfig` : fréquence d'échantillonnage PCM, canaux (1 ou 2), débit cible (de 8 à 384 kbps) et échantillons par canal dans une trame (960 est la longueur de trame DAB+). `validate()` vérifie les plages.
- `PcmFrame` : une trame de flottants entrelacés entre -1 et +1, exactement `frame_samples * channels` valeurs.
- `AccessUnit` : les octets produits par un codec pour une trame.
- `Codec` (abstrait) : `name()`, `test_only()`, `state()`, `configure()`, `encode()`, `flush()`, `reset()`. Les méthodes qui peuvent échouer renvoient une chaîne vide en cas de succès et le problème sinon. L'état est `Unconfigured`, `Ready` ou `Failed` ; un encodage raté laisse le codec en `Failed` sans rien ajouter, et seul `reset()` le remet en état.
- `NullTestCodec` (`null-test`) : ne compresse pas. Chaque unité d'accès est la trame en PCM 16 bits petit-boutiste. Il n'existe que pour les tests sur machine hôte, déclare `test_only()` et le catalogue le refuse sauf si `allow_test_codecs` est activé. Ne jamais l'utiliser pour émettre.
- `CodecCatalog` : crée un codec configuré par son nom à partir des fabriques qui y sont enregistrées. Le nom `none` (par défaut) ne crée rien.
- `parse_codec_selection()` : lit le nom du codec, `allow_test_codecs` et les valeurs de `CodecConfig` dans un texte de configuration ; voir `docs/examples/codec.conf`. Toutes les valeurs sont dans le fichier, aucune dans le code.

Un greffon implémente `Codec`, enregistre une fabrique dans le catalogue et se choisit avec `codec = <nom>`. L'encodeur AAC de ce dépôt est aussi proposé comme un tel greffon, essayé avec des tests sur PC ; rien de tout cela n'a tourné sur du matériel SYNWAVE.

### Processeur audio multibande FM

`include/synwave/fm_processor.hpp` transforme un audio stéréo propre à 48 kHz en audio traité à 192 kHz avec préaccentuation, prêt pour le générateur stéréo de SYNWAVE-MUX : coupe-bas, rotateur de phase, contrôle lent du niveau avec porte de silence, cinq bandes avec compresseur et limiteur anticipé, préaccentuation, écrêteur avec correction des dépassements et un limiteur final qui ne laisse aucun échantillon au-dessus du plafond configuré. Le retard est fixe (4,5 ms avec les réglages par défaut). Le DAB+ n'y passe pas. Il n'a tourné que sur un ordinateur, rien ne l'appelle encore sur l'équipement et personne n'a jugé son rendu à l'écoute ; voir `docs/PROCESSOR.md`. Chaque bande peut aussi avoir son propre contrôle de niveau lent, désactivé par défaut, et les compresseurs et limiteurs de bande peuvent être coupés.

### Supertrame audio DAB+

`include/synwave/dabplus_superframe.hpp` range les unités d'accès de 120 ms d'audio dans la supertrame de l'ETSI TS 102 563 : l'en-tête (paramètres audio, positions des unités d'accès et code Fire), chaque unité d'accès avec son CRC et les octets de contrôle Reed-Solomon RS(120, 110) avec entrelacement virtuel, 120 octets pour chaque tranche de 8 kbit/s du sous-canal. Les unités d'accès doivent totaliser `au_payload_bytes()`, un greffon de codec doit donc les dimensionner en conséquence. `read_super_frame` vérifie et déballe, sans corriger les erreurs. La construction prend les unités d'accès telles quelles, les données associées au programme doivent donc déjà s'y trouver. Avec l'encodeur AAC de ce dépôt, le récepteur logiciel dablin l'a décodé en CI ; pas essayé avec un récepteur radio.

### Données associées au programme : étiquette dynamique et DL Plus

`include/synwave/dab_pad.hpp` envoie un texte avec l'audio : l'étiquette dynamique de l'ETSI EN 300 401 (article 7.4) et la commande de balises DL Plus de l'ETSI TS 102 980.

- `Inserter::set_message` prend une étiquette d'au plus 128 octets (UTF-8, ou le répertoire EBU Latin avec un octet par caractère) et jusqu'à quatre balises DL Plus ; `next_pad_field` renvoie les octets X-PAD et F-PAD de la trame audio ou de l'unité d'accès suivante et répète l'étiquette jusqu'à ce qu'elle change. `clear_display` demande aux récepteurs de l'effacer.
- L'étiquette passe en segments de 16 octets, chacun avec son CRC, et en entier avant sa commande DL Plus ; les bits de bascule et de lien suivent les changements. X-PAD court et X-PAD de taille variable, un sous-champ de données par champ.
- `data_stream_element` enveloppe un champ PAD comme premier élément d'une unité d'accès DAB+ (ETSI TS 102 563, article 5.4). Le greffon de codec doit lui laisser de la place, et le PAD d'une unité d'accès appartient à l'audio de la suivante.
- Les réglages et l'étiquette viennent d'un texte, voir `docs/examples/pad.conf`.

Non fait : plus d'un sous-champ de données par champ et la signalisation de l'application dans le FIC, qui revient au multiplexeur. Le texte a été relu en CI par le récepteur logiciel de SYNWAVE-TOOLS, pas par un récepteur radio.

### Entrées audio, EDI et données de programme

`include/synwave/stream_input.hpp` fournit l'audio au service : un fichier en boucle, du PCM brut sur TCP, du RTP en L16 ou L24, de l'AES67 décrit par un fichier SDP, une carte son (USB comprise) via ALSA, un flux HTTP de type Icecast ou un programme de l'utilisateur. Une source à horloge propre est rééchantillonnée sur celle du service, les vumètres (crête, RMS, crête maintenue, écrêtage) et le silence sont signalés, et aucun décodeur d'audio compressé n'est inclus. Le multiplexeur est alimenté en EDI sur TCP ou UDP, avec PFT et Reed-Solomon si on le souhaite. L'étiquette dynamique peut alterner le titre et des messages de la station, et les images viennent d'un dossier surveillé. Les détails sont dans `docs/RUNNING.md`. Il accepte aussi une chaîne GStreamer (`gst:`), tout ce que VLC lit (`vlc:`) et un client JACK (`jack:`), à travers les programmes de ces projets ; aucun n'est inclus ni lié.

### Modes de canaux : matrice de prise en charge

| Mode | AAC LC / HE-AAC (DAB+) | HE-AAC v2 (DAB+) | Layer II (DAB) |
|---|---|---|---|
| `mono` | oui | non | oui |
| `stereo` | oui | non | oui |
| `joint_stereo` | oui | non | oui |
| `dual_mono` | non | non | oui |
| `parametric_stereo` | non | oui | non |

`channel_mode` choisit le mode (`auto` par défaut) ; une combinaison qui ne peut pas être codée est refusée avec sa raison. Le DAB+ prend 48000 ou 32000 échantillons par seconde, Layer II 48000 ou 24000. Les entrées de 3 à 8 canaux peuvent être réduites à la stéréo (désactivé par défaut). MPEG Surround n'est pas réalisé. `docs/SUPPORT_MATRIX.md` liste chaque débit, décodé avec un décodeur qui n'est pas le nôtre.

## 🔧 Ce qui existe aujourd'hui

- Entrée audio : PCM entrelacé (16 bits, 24 bits, flottant 32 bits ; 1 à 8 canaux) converti en flottants, les fréquences d'échantillonnage admises venant d'un texte de configuration.
- Chemin FM : préaccentuation de 50 us (par défaut) ou 75 us, ou aucune, à 96 kHz ou plus ; un audio à une autre fréquence doit d'abord être rééchantillonné.
- DAB+ : un modèle de données d'ensemble, de services, de composants et de texte d'étiquette dynamique, avec validation et lecteur de texte, la mise en supertrames audio d'unités d'accès déjà codées, et l'étiquette dynamique avec balises DL Plus en données associées au programme. Codage audio en AAC LC, HE-AAC et HE-AAC v2, et en MPEG Layer II pour le DAB classique.
- Un processeur audio multibande pour la FM (entrée 48 kHz, sortie 192 kHz), sous forme de bibliothèque essayée sur des signaux synthétiques.
- Un encodeur AAC LC propre au projet code l'audio pour le DAB+ (`source = aac` dans le service, à 48 kHz). L'AAC LC vise environ 96 kbit/s et plus en stéréo, le HE-AAC (SBR, désactivé par défaut, toujours utilisé à 48 kbit/s et moins) environ 32 à 80 kbit/s et le HE-AAC v2 (stéréo paramétrique, désactivé par défaut) environ 24 à 48 kbit/s ; il a été vérifié avec des décodeurs logiciels, ni à l'oreille ni avec un récepteur. L'AAC peut exiger une licence de brevets (`docs/CODEC_STAGES.md`).
- Un service fait fonctionner les deux voies : des supertrames DAB+ avec un son muet ou issu d'un encodeur externe choisi par l'utilisateur, avec étiquette dynamique et diaporama, vers un fichier ou en EDI sur TCP.
- `synwave-dabframes` met un fichier d'unités d'accès, traitées comme des octets opaques, en supertrames DAB+ pour SYNWAVE-MUX et les vérifie ; il y a aussi une couche de trames pour l'audio DAB classique (MPEG Layer II). Aucun des deux ne code de l'audio. Il peut aussi placer le label dynamique et le diaporama MOT dans ces supertrames (non essayé avec un récepteur).

Tous les réglages viennent de textes de configuration, voir `docs/examples/`. Tout tourne sur une machine hôte avec des données synthétiques ; rien n'a encore tourné sur du matériel SYNWAVE.
- Entrées en direct (cartes son ALSA et USB, AES67 et RTP) avec compensation de la dérive d'horloge, niveaux et détection de silence ; sortie EDI sur TCP et UDP ; vérifiées en CI avec d'autres programmes sur l'adresse de bouclage, pas avec du matériel réel.
- AAC LC et HE-AAC utilisent par défaut un second modèle psychoacoustique (`psy_model = improved` ; `classic` garde le premier). Il se rapproche davantage de la source que le premier et en reste plus éloigné que les encodeurs de référence.

## 📊 État du projet

| Élément | État |
|---|---|
| Structure, tests et CI | 🟡 |
| Fonctions | 🟡 |
| Validation sur matériel réel | 🔴 |

🟡 commencé, 💡 prévu, 🔴 non fait.

## 📂 Structure du dépôt

```text
SYNWAVE-ENCODER/
├── .github/
│       # Flux de travail et modèles
├── docs/
│       # Documentation et sources des figures
├── images/
│       # Bannière, icône et figures
├── include/
│       # En-têtes publics
├── tests/
│       # Tests
├── tools/
│       # Outils et validateur du dépôt
├── README.md, README_deu.md, README_fra.md, README_ita.md
│   README_jpn.md, README_por.md, README_spa.md, README_zho.md
│       # Ce document en huit langues
├── CODE_OF_CONDUCT.md, CONTRIBUTING.md, SECURITY.md
│   SUPPORT.md
│       # Contribution, conduite, sécurité et assistance
├── .gitattributes, .gitignore
│       # Réglages Git
├── CMakeLists.txt
│       # Configuration de compilation
├── build-test.bat, build-test.sh, build.bat, build.sh
│   test.bat, test.sh
│       # Lanceurs de compilation, test et exécution
├── CHANGELOG.md
│       # Historique des changements
├── LICENSE
│       # Texte de la licence
└── synwave.project.json
        # Manifeste du projet
```

<p align="center">
  <img src="images/repository-structure.svg" alt="Structure du dépôt" width="100%">
</p>

## 🚀 Prise en main

Vérifiez le dépôt, puis compilez et testez. Les compilations s'exécutent aussi sur GitHub Actions.

```bash
python tools/synwave_ci_validate.py
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

## 🛡️ Sécurité

Rien n'émet par défaut. L'armement est distinct de la configuration, l'inhibition RF matérielle indépendante a le dernier mot, et une valeur périmée ou absente est inconnue, jamais valide. Émettre exige une autorisation dans la plupart des pays.

## 🔗 Dépôts liés

**SYNWAVE** est composé de dépôts indépendants. Chacun a sa version, ses tests et son README ; voici toute la famille :

* **[SYNWAVE-CORE](https://github.com/JuanenRac/SYNWAVE-CORE)** - Le modèle commun de SYNWAVE : les contrats et définitions sur lesquels reposent les autres dépôts.
* **[SYNWAVE-DOCS](https://github.com/JuanenRac/SYNWAVE-DOCS)** - La documentation publique de SYNWAVE et les outils qui dessinent la marque et écrivent les README de tous les dépôts.
* **[SYNWAVE-SERVER](https://github.com/JuanenRac/SYNWAVE-SERVER)** - Le serveur de SYNWAVE : le point unique auquel les clients s'adressent pour l'API, l'état et l'orchestration.
* **[SYNWAVE-STUDIO](https://github.com/JuanenRac/SYNWAVE-STUDIO)** - L'application web pour configurer et exploiter SYNWAVE depuis un ordinateur.
* **[SYNWAVE-HMI](https://github.com/JuanenRac/SYNWAVE-HMI)** - La console locale de l'équipement, sur un écran tactile ESP32-P4.
* **[SYNWAVE-HMI-NETWORK](https://github.com/JuanenRac/SYNWAVE-HMI-NETWORK)** - Un panneau autonome pour l'établi ou le mur : un écran tactile ESP32-P4 de 10,1 pouces qui fonctionne seul et joint le serveur par Ethernet ou Wi-Fi.
* **[SYNWAVE-ANDROID](https://github.com/JuanenRac/SYNWAVE-ANDROID)** - L'application Android pour superviser et piloter SYNWAVE depuis un téléphone ou une tablette.
* **[SYNWAVE-IOS](https://github.com/JuanenRac/SYNWAVE-IOS)** - L'application iPhone pour superviser et piloter SYNWAVE, portage de l'application Android.
* **[SYNWAVE-WATCH-ANDROID](https://github.com/JuanenRac/SYNWAVE-WATCH-ANDROID)** - L'application Wear OS pour les alertes et un bref résumé de l'état au poignet.
* **[SYNWAVE-MEDIA](https://github.com/JuanenRac/SYNWAVE-MEDIA)** - Acquisition des médias : sources, tampons, rééchantillonnage et métadonnées avant l'encodage.
* **SYNWAVE-ENCODER** (ce dépôt) - Les moteurs d'encodage de SYNWAVE, développés par le projet.
* **[SYNWAVE-MUX](https://github.com/JuanenRac/SYNWAVE-MUX)** - Multiplexage selon la norme de diffusion, pour la FM et le DAB.
* **[SYNWAVE-BROADCAST](https://github.com/JuanenRac/SYNWAVE-BROADCAST)** - Planification et coordination des services diffusés : profils, continuité et bascule.
* **[SYNWAVE-CONTROL](https://github.com/JuanenRac/SYNWAVE-CONTROL)** - La frontière entre les services et le matériel : abstraction, pilotes et supervision.
* **[SYNWAVE-FPGA](https://github.com/JuanenRac/SYNWAVE-FPGA)** - La conception FPGA : la partie temps réel du trajet du signal et ses protections matérielles.
* **[SYNWAVE-RF](https://github.com/JuanenRac/SYNWAVE-RF)** - Contrôle RF : profils, autorisation d'émettre, données d'étalonnage et télémétrie.
* **[SYNWAVE-RF-ANALYZER](https://github.com/JuanenRac/SYNWAVE-RF-ANALYZER)** - Acquisition et mesure sur un échantillon couplé du signal de sortie.
* **[SYNWAVE-HARDWARE](https://github.com/JuanenRac/SYNWAVE-HARDWARE)** - Les fichiers de conception de la carte porteuse : convertisseurs, horloges, RF bas niveau et verrouillage.
* **[SYNWAVE-PA](https://github.com/JuanenRac/SYNWAVE-PA)** - La conception d'étages de puissance FM et DAB séparés, avec filtres et refroidissement.
* **[SYNWAVE-POWER](https://github.com/JuanenRac/SYNWAVE-POWER)** - La conception des alimentations, de la distribution continue, des protections et de l'ordre de mise sous tension.
* **[SYNWAVE-FIRMWARE](https://github.com/JuanenRac/SYNWAVE-FIRMWARE)** - Le micrologiciel des contrôleurs des modules : étages de puissance, alimentations et superviseur auxiliaire.
* **[SYNWAVE-OS](https://github.com/JuanenRac/SYNWAVE-OS)** - L'image Linux du module de calcul, avec ses services, ses mises à jour et sa récupération.
* **[SYNWAVE-INFRA](https://github.com/JuanenRac/SYNWAVE-INFRA)** - Livraison : empaquetage, signature, listes de composants, déploiement et retour arrière.
* **[SYNWAVE-TOOLS](https://github.com/JuanenRac/SYNWAVE-TOOLS)** - Outils de développement : validateurs, diagnostic, analyse de journaux et aides de laboratoire.
* **[SYNWAVE-TEST](https://github.com/JuanenRac/SYNWAVE-TEST)** - Simulateurs, vecteurs de conformité et bancs d'essai pour tout l'écosystème.
* **[SYNWAVE-SDK](https://github.com/JuanenRac/SYNWAVE-SDK)** - Bibliothèques clientes pour les programmes qui utilisent l'API publique de SYNWAVE.
* **[SYNWAVE-UPDATER](https://github.com/JuanenRac/SYNWAVE-UPDATER)** - Trouve, installe et met à jour les dépôts SYNWAVE sur un ordinateur, un projet à la fois, en ligne de commande ou dans une fenêtre en huit langues.

## 👤 Auteur

**JuanenRac (Electro Hobby 3D)** · electrohobby3d@gmail.com

## 📄 Licence

Voir [LICENSE](LICENSE) (GPL-3.0-or-later).
