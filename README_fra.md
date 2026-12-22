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
  <img src="https://img.shields.io/badge/Version-0.0.2-D90429.svg" alt="Version: 0.0.2">
  <img src="https://img.shields.io/badge/Maturity-scaffolding-0B0B0D.svg" alt="Maturity: scaffolding">
</p>

---

**État réel:** Ce dépôt est une ossature. Rien n'est implémenté au-delà de ce qui est indiqué ci-dessous, et rien n'a fonctionné sur du matériel SYNWAVE réel.

---

## 📋 En un coup d'œil

| | |
|---|---|
| Version | `0.0.2` |
| Maturité | Ossature |
| Technologies | C++20 |
| Cible | Linux sur le module de calcul |
| Licence | GPL-3.0-or-later |

## 📡 De quoi il s'agit

Les moteurs d'encodage de SYNWAVE, développés par le projet.

SYNWAVE est un projet d'émetteur-excitateur numérique FM (87-108 MHz) et DAB (174-230 MHz) avec une sortie RF bas niveau pour amplificateurs externes. Ce sont des objectifs de conception, non des mesures.

## 🧩 Architecture

<p align="center">
  <img src="images/architecture.svg" alt="Architecture" width="100%">
</p>

Il reçoit les échantillons de SYNWAVE-MEDIA et remet les trames à SYNWAVE-MUX. L'équipement n'inclut aucun codec DAB+ : le multiplex DAB arrive déjà codé (ETI ou EDI) et chaque utilisateur peut ajouter un encodeur DAB+. La première version doit avoir un processeur audio multibande complet pour la FM, pas encore écrit.

### Périmètre de la première étape de laboratoire

FM seulement, une porteuse, pas d'amplificateur de puissance. Le travail commence en même temps par le chemin FM (audio stéréo préparé pour le composite) et par un modèle de données DAB+. SYNWAVE-MUX fabrique le composite FM et les données RDS ; ce dépôt ne fait que coder et préparer l'audio et la signalisation des services.

### Interface de codec enfichable

`include/synwave/codec.hpp` définit comment un codec audio se branche. SYNWAVE ne fournit, ne lie ni ne distribue aucun codec audio réel : l'audio DAB+ exige du HE-AAC, et tout encodeur ouvert pour lui a des conditions de licence ou de brevet incompatibles avec la GPL de ce projet. L'interface permet d'écrire et de tester sans lui l'assemblage des trames DAB+ (SYNWAVE-MUX construit le FIC, le MSC et l'ensemble) et laisse l'utilisateur brancher le codec de son choix, fourni à part et jamais ajouté à ce dépôt.

- `CodecConfig` : fréquence d'échantillonnage PCM, canaux (1 ou 2), débit cible (de 8 à 384 kbps) et échantillons par canal dans une trame (960 est la longueur de trame DAB+). `validate()` vérifie les plages.
- `PcmFrame` : une trame de flottants entrelacés entre -1 et +1, exactement `frame_samples * channels` valeurs.
- `AccessUnit` : les octets produits par un codec pour une trame.
- `Codec` (abstrait) : `name()`, `test_only()`, `state()`, `configure()`, `encode()`, `flush()`, `reset()`. Les méthodes qui peuvent échouer renvoient une chaîne vide en cas de succès et le problème sinon. L'état est `Unconfigured`, `Ready` ou `Failed` ; un encodage raté laisse le codec en `Failed` sans rien ajouter, et seul `reset()` le remet en état.
- `NullTestCodec` (`null-test`) : ne compresse pas. Chaque unité d'accès est la trame en PCM 16 bits petit-boutiste. Il n'existe que pour les tests sur machine hôte, déclare `test_only()` et le catalogue le refuse sauf si `allow_test_codecs` est activé. Ne jamais l'utiliser pour émettre.
- `CodecCatalog` : crée un codec configuré par son nom à partir des fabriques qui y sont enregistrées. Le nom `none` (par défaut) ne crée rien.
- `parse_codec_selection()` : lit le nom du codec, `allow_test_codecs` et les valeurs de `CodecConfig` dans un texte de configuration ; voir `docs/examples/codec.conf`. Toutes les valeurs sont dans le fichier, aucune dans le code.

Un greffon implémente `Codec`, enregistre une fabrique dans le catalogue et se choisit avec `codec = <nom>`. Rien de tout cela n'a tourné avec un codec réel ni sur du matériel SYNWAVE.

## 🔧 Ce qui existe aujourd'hui

- Entrée audio : PCM entrelacé (16 bits, 24 bits, flottant 32 bits ; mono ou stéréo) converti en flottants, les fréquences d'échantillonnage admises venant d'un texte de configuration.
- Chemin FM : préaccentuation de 50 us (par défaut) ou 75 us, ou aucune, à 96 kHz ou plus ; un audio à une autre fréquence doit d'abord être rééchantillonné.
- DAB+ : un modèle de données d'ensemble, de services, de composants et de texte d'étiquette dynamique, avec validation et lecteur de texte. Pas de codage DAB+.
- Un registre de codecs en C++ qui indique qu'aucun codec n'est encore disponible, et l'interface de codec enfichable décrite plus haut. Il n'y a pas de codec audio réel.

Tous les réglages viennent de textes de configuration, voir `docs/examples/`. Tout tourne sur une machine hôte avec des données synthétiques ; rien n'a encore tourné sur du matériel SYNWAVE.

## 📊 État du projet

| Élément | État |
|---|---|
| Ossature, tests et CI | 🟡 |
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
* **[SYNWAVE-ANDROID](https://github.com/JuanenRac/SYNWAVE-ANDROID)** - L'application Android pour superviser et piloter SYNWAVE depuis un téléphone ou une tablette.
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
