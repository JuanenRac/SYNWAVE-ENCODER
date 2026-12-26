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
  <a href="README_ita.md">Italiano</a> |
  <a href="README_jpn.md">日本語</a> |
  <a href="README_zho.md">简体中文</a> |
  <b>Português</b>
</p>

**Os motores de codificação do SYNWAVE, desenvolvidos pelo projeto.**

<p align="center">
  <img src="https://img.shields.io/badge/License-GPL%203.0--or--later-D90429.svg" alt="GPL-3.0-or-later">
  <img src="https://img.shields.io/badge/Language-C%2B%2B20-5E656E.svg" alt="Language: C++20">
  <img src="https://img.shields.io/badge/Version-0.0.9-D90429.svg" alt="Version: 0.0.9">
  <img src="https://img.shields.io/badge/Maturity-functional-0B0B0D.svg" alt="Maturity: functional">
</p>

---

**Estado real:** Este repositório está numa fase inicial. Só está implementado o indicado abaixo e nada foi executado em hardware real SYNWAVE.

---

## 📋 Resumo

| | |
|---|---|
| Versão | `0.0.9` |
| Maturidade | Funcional |
| Tecnologia | C++20 |
| Destino | Linux no módulo de computação |
| Licença | GPL-3.0-or-later |
| Testes | 39 (`ctest`) |

## 📡 O que é

Os motores de codificação do SYNWAVE, desenvolvidos pelo projeto.

O SYNWAVE é um projeto de emissor e excitador digital FM (87-108 MHz) e DAB (174-230 MHz) com saída RF de baixo nível para amplificadores externos. São objetivos de desenho, não valores medidos.

## 🧩 Arquitetura

<p align="center">
  <img src="images/architecture.svg" alt="Arquitetura" width="100%">
</p>

Recebe as amostras do SYNWAVE-MEDIA e entrega as tramas ao SYNWAVE-MUX. O áudio DAB+ pode ser codificado pelo seu próprio codificador AAC LC ou por um externo, e um multiplex também pode chegar já codificado (ETI ou EDI). Está escrito, como biblioteca, um processador de áudio multibanda para FM, que só correu num computador.

### Âmbito do primeiro passo de laboratório

Apenas FM, uma portadora, sem amplificador de potência. O trabalho começa ao mesmo tempo pelo caminho FM (áudio estéreo preparado para o composto) e por um modelo de dados DAB+. O SYNWAVE-MUX faz o composto FM e os dados RDS; este repositório apenas codifica e prepara o áudio e a sinalização de serviços.

### Interface de codec encaixável

`include/synwave/codec.hpp` define como se liga um codec de áudio. O O SYNWAVE não liga nem distribui nenhum codec de terceiros: o codificador AAC LC e HE-AAC deste repositório é próprio (`docs/CODEC_STAGES.md`, com a nota sobre patentes). A interface permite ainda encaixar um codec à escolha do utilizador, fornecido à parte.

- `CodecConfig`: taxa de amostragem PCM, canais (1 ou 2), débito binário alvo (de 8 a 384 kbps) e amostras por canal numa trama (960 é o comprimento da trama DAB+). `validate()` verifica os intervalos.
- `PcmFrame`: uma trama de valores de vírgula flutuante entrelaçados entre -1 e +1, exatamente `frame_samples * channels` valores.
- `AccessUnit`: os bytes que um codec produziu para uma trama.
- `Codec` (abstrato): `name()`, `test_only()`, `state()`, `configure()`, `encode()`, `flush()`, `reset()`. Os métodos que podem falhar devolvem uma cadeia vazia em caso de sucesso e o problema no caso contrário. O estado é `Unconfigured`, `Ready` ou `Failed`; uma codificação falhada deixa o codec em `Failed` sem acrescentar nada, e só `reset()` o recupera.
- `NullTestCodec` (`null-test`): não comprime. Cada unidade de acesso é a trama em PCM de 16 bits little-endian. Existe só para testes no computador anfitrião, declara `test_only()` e o catálogo recusa-o a menos que `allow_test_codecs` esteja ativo. Nunca o use para transmitir.
- `CodecCatalog`: cria um codec configurado pelo nome a partir das fábricas nele registadas. O nome `none` (por omissão) não cria nada.
- `parse_codec_selection()`: lê o nome do codec, `allow_test_codecs` e os valores de `CodecConfig` de um texto de configuração; veja `docs/examples/codec.conf`. Todos os valores estão no ficheiro, nenhum no código.

Um módulo implementa `Codec`, regista uma fábrica no catálogo e escolhe-se com `codec = <nome>`. O codificador AAC deste repositório é também oferecido como um módulo deste tipo, experimentado com testes no PC; nada disto correu em hardware SYNWAVE.

### Processador de áudio multibanda para FM

O `include/synwave/fm_processor.hpp` transforma áudio estéreo limpo a 48 kHz em áudio processado a 192 kHz com pré-ênfase, pronto para o gerador estéreo do SYNWAVE-MUX: corte de graves, rotador de fase, controlo lento de nível com porta de silêncio, cinco bandas com compressor e limitador antecipativo, pré-ênfase, ceifador com correção de sobre-impulsos e um limitador final que não deixa passar nenhuma amostra acima do teto configurado. O atraso é fixo (4,5 ms com as definições por omissão). O DAB+ não passa por ele. Só correu num computador, ainda nada o chama no equipamento e ninguém avaliou o seu som de ouvido; veja `docs/PROCESSOR.md`. Cada banda pode ainda ter um controlo de nível lento próprio, desligado por predefinição, e os compressores e limitadores de banda podem ser desligados.

### Supertrama de áudio DAB+

O `include/synwave/dabplus_superframe.hpp` empacota as unidades de acesso de 120 ms de áudio na supertrama da ETSI TS 102 563: o cabeçalho (parâmetros de áudio, posições das unidades de acesso e código Fire), cada unidade de acesso com o seu CRC e os bytes de verificação Reed-Solomon RS(120, 110) com entrelaçamento virtual, 120 bytes por cada 8 kbit/s do subcanal. As unidades de acesso têm de somar `au_payload_bytes()`, pelo que um módulo de codec tem de as dimensionar para isso. O `read_super_frame` verifica e desempacota, sem corrigir erros. O construtor usa as unidades de acesso tal como estão, por isso os dados associados ao programa já têm de vir nelas. Com o codificador AAC deste repositório, o recetor por software dablin descodificou-o em CI; não foi experimentado com um recetor de rádio.

### Dados associados ao programa: etiqueta dinâmica e DL Plus

O `include/synwave/dab_pad.hpp` envia um texto com o áudio: a etiqueta dinâmica da ETSI EN 300 401 (secção 7.4) e o comando de marcas DL Plus da ETSI TS 102 980.

- `Inserter::set_message` recebe uma etiqueta até 128 bytes (UTF-8, ou o repertório EBU Latin com um byte por carácter) e até quatro marcas DL Plus; `next_pad_field` devolve os bytes X-PAD e F-PAD da trama de áudio ou unidade de acesso seguinte e repete a etiqueta até mudar. `clear_display` pede aos recetores que a retirem.
- A etiqueta segue em segmentos de 16 bytes, cada um com o seu CRC, e por inteiro antes do seu comando DL Plus; os bits de alternância e de ligação acompanham as mudanças. X-PAD curto e X-PAD de tamanho variável, um subcampo de dados por campo.
- `data_stream_element` envolve um campo PAD como primeiro elemento de uma unidade de acesso DAB+ (ETSI TS 102 563, secção 5.4). O módulo de codec tem de lhe deixar espaço, e o PAD de uma unidade de acesso pertence ao áudio da seguinte.
- As definições e a etiqueta vêm de um texto, veja `docs/examples/pad.conf`.

Por fazer: mais de um subcampo de dados por campo e a sinalização da aplicação no FIC, que cabe ao multiplexador. O texto foi lido em CI pelo recetor por software do SYNWAVE-TOOLS, não por um recetor de rádio.

### Entradas de áudio, EDI e dados do programa

O `include/synwave/stream_input.hpp` dá o áudio ao serviço: um ficheiro em ciclo, PCM em bruto por TCP, RTP com L16 ou L24, AES67 descrito por um ficheiro SDP, uma placa de som (também USB) por ALSA, um fluxo HTTP do tipo Icecast ou um programa do utilizador. Uma fonte com relógio próprio é reamostrada para o do serviço, os vúmetros (pico, RMS, pico retido, saturação) e o silêncio são comunicados e não é incluído nenhum descodificador de áudio comprimido. O multiplexador é alimentado com EDI por TCP ou UDP, com PFT e Reed-Solomon se se quiser. A etiqueta dinâmica pode alternar o título com mensagens da estação e as imagens vêm de uma pasta vigiada. Os pormenores estão em `docs/RUNNING.md`. Aceita ainda um pipeline GStreamer (`gst:`), tudo o que o VLC reproduz (`vlc:`) e um cliente JACK (`jack:`), através dos programas desses projetos; nenhum é incluído nem ligado.

### Modos de canal: matriz de suporte

| Modo | AAC LC / HE-AAC (DAB+) | HE-AAC v2 (DAB+) | Layer II (DAB) |
|---|---|---|---|
| `mono` | sim | não | sim |
| `stereo` | sim | não | sim |
| `joint_stereo` | sim | não | sim |
| `dual_mono` | não | não | sim |
| `parametric_stereo` | não | sim | não |

`channel_mode` escolhe o modo (`auto` por predefinição); uma combinação que não pode ser codificada é recusada com o motivo. O DAB+ aceita 48000 ou 32000 amostras por segundo, o Layer II 48000 ou 24000. As entradas de 3 a 8 canais podem ser misturadas para estéreo (desligado por predefinição). O MPEG Surround não está implementado. `docs/SUPPORT_MATRIX.md` lista cada débito binário, descodificado com um descodificador que não é nosso.

## 🔧 O que existe hoje

- Entrada de áudio: PCM entrelaçado (16 bits, 24 bits, vírgula flutuante de 32 bits; de 1 a 8 canais) convertido em valores de vírgula flutuante, com as taxas de amostragem permitidas lidas de um texto de configuração.
- Caminho FM: pré-ênfase de 50 us (por omissão) ou 75 us, ou nenhuma, a funcionar a 96 kHz ou mais; o áudio com outra taxa tem de ser reamostrado antes.
- DAB+: um modelo de dados de multiplex, serviços, componentes e texto de etiqueta dinâmica, com validação e leitor de texto, o empacotamento de unidades de acesso já codificadas em supertramas de áudio e a etiqueta dinâmica com marcas DL Plus como dados associados ao programa. Codificação de áudio em AAC LC, HE-AAC e HE-AAC v2, e em MPEG Layer II para o DAB clássico.
- Um processador de áudio multibanda para FM (entrada a 48 kHz, saída a 192 kHz), como biblioteca experimentada com sinais sintéticos.
- Um codificador AAC LC próprio codifica o áudio para DAB+ (`source = aac` no serviço, a 48 kHz). O AAC LC destina-se a cerca de 96 kbit/s ou mais em estéreo; o HE-AAC (SBR, desligado por predefinição, usado sempre a 48 kbit/s ou menos), a cerca de 32 a 80 kbit/s, e o HE-AAC v2 (estéreo paramétrico, desligado por predefinição), a cerca de 24 a 48 kbit/s; foi verificado com descodificadores por software, não de ouvido nem com um recetor. O AAC pode exigir uma licença de patentes (`docs/CODEC_STAGES.md`).
- Um serviço executa os dois caminhos: supertramas DAB+ com áudio em silêncio ou de um codificador externo escolhido pelo utilizador, com etiqueta dinâmica e diapositivos, para um ficheiro ou como EDI por TCP.
- O `synwave-dabframes` empacota um ficheiro de unidades de acesso, tratadas como bytes opacos, em supertramas DAB+ para o SYNWAVE-MUX e verifica-as; há também uma camada de tramas para o áudio DAB clássico (MPEG Layer II). Nenhum codifica áudio. Pode também colocar a etiqueta dinâmica e a apresentação MOT nessas supertramas (não experimentado com um recetor).

Todas as definições vêm de textos de configuração, veja `docs/examples/`. Tudo corre num computador anfitrião com dados sintéticos; ainda nada correu em hardware SYNWAVE.
- Entradas em direto (placas de som ALSA e USB, AES67 e RTP) com compensação da deriva do relógio, níveis e deteção de silêncio; saída EDI por TCP e UDP; verificadas em CI com outros programas pelo endereço de retorno, não com equipamento real.
- AAC LC e HE-AAC usam por omissão um segundo modelo psicoacústico (`psy_model = improved`; `classic` mantém o primeiro). Aproxima-se mais do original do que o primeiro e fica ainda mais longe dele do que os codificadores de referência.

## 📊 Estado do projeto

| Item | Estado |
|---|---|
| Estrutura, testes e CI | 🟡 |
| Funcionalidades | 🟡 |
| Validação em hardware real | 🔴 |

🟡 iniciado, 💡 previsto, 🔴 por fazer.

## 📂 Estrutura do repositório

```text
SYNWAVE-ENCODER/
├── .github/
│       # Fluxos de trabalho e modelos
├── docs/
│       # Documentação e fontes das figuras
├── images/
│       # Banner, ícone e figuras
├── include/
│       # Cabeçalhos públicos
├── tests/
│       # Testes
├── tools/
│       # Ferramentas e validador
├── README.md, README_deu.md, README_fra.md, README_ita.md
│   README_jpn.md, README_por.md, README_spa.md, README_zho.md
│       # Este documento em oito idiomas
├── CODE_OF_CONDUCT.md, CONTRIBUTING.md, SECURITY.md
│   SUPPORT.md
│       # Contribuição, conduta, segurança e apoio
├── .gitattributes, .gitignore
│       # Definições do Git
├── CMakeLists.txt
│       # Configuração de compilação
├── build-test.bat, build-test.sh, build.bat, build.sh
│   test.bat, test.sh
│       # Lançadores para compilar, testar e executar
├── CHANGELOG.md
│       # Histórico de alterações
├── LICENSE
│       # Texto da licença
└── synwave.project.json
        # Manifesto do projeto
```

<p align="center">
  <img src="images/repository-structure.svg" alt="Estrutura do repositório" width="100%">
</p>

## 🚀 Primeiros passos

Verifique o repositório e depois compile e teste. As compilações também correm no GitHub Actions.

```bash
python tools/synwave_ci_validate.py
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

## 🛡️ Segurança

Nada emite por omissão. Armar é distinto de configurar, a inibição de RF por hardware, independente, tem a última palavra, e um valor desatualizado ou em falta é desconhecido, nunca bom. Emitir exige licença na maioria dos países.

## 🔗 Repositórios relacionados

**SYNWAVE** é composto por repositórios independentes. Cada um tem a sua versão, os seus testes e o seu README; esta é a família completa:

* **[SYNWAVE-CORE](https://github.com/JuanenRac/SYNWAVE-CORE)** - O modelo comum do SYNWAVE: os contratos e definições em que os outros repositórios assentam.
* **[SYNWAVE-DOCS](https://github.com/JuanenRac/SYNWAVE-DOCS)** - A documentação pública do SYNWAVE e as ferramentas que desenham a marca e escrevem os README de todos os repositórios.
* **[SYNWAVE-SERVER](https://github.com/JuanenRac/SYNWAVE-SERVER)** - O servidor do SYNWAVE: o ponto único com que os clientes falam para a API, o estado e a orquestração.
* **[SYNWAVE-STUDIO](https://github.com/JuanenRac/SYNWAVE-STUDIO)** - A aplicação web para configurar e operar o SYNWAVE a partir de um computador.
* **[SYNWAVE-HMI](https://github.com/JuanenRac/SYNWAVE-HMI)** - A consola local do equipamento, num ecrã tátil ESP32-P4.
* **[SYNWAVE-HMI-NETWORK](https://github.com/JuanenRac/SYNWAVE-HMI-NETWORK)** - Um painel autónomo para a bancada ou a parede: um ecrã tátil ESP32-P4 de 10,1 polegadas que funciona sozinho e chega ao servidor por Ethernet ou Wi-Fi.
* **[SYNWAVE-ANDROID](https://github.com/JuanenRac/SYNWAVE-ANDROID)** - A aplicação Android para supervisionar e controlar o SYNWAVE a partir de um telemóvel ou tablet.
* **[SYNWAVE-IOS](https://github.com/JuanenRac/SYNWAVE-IOS)** - A aplicação para iPhone para supervisionar e controlar o SYNWAVE, uma adaptação da versão Android.
* **[SYNWAVE-WATCH-ANDROID](https://github.com/JuanenRac/SYNWAVE-WATCH-ANDROID)** - A aplicação Wear OS para alertas e um resumo breve do estado no pulso.
* **[SYNWAVE-MEDIA](https://github.com/JuanenRac/SYNWAVE-MEDIA)** - Ingestão de média: fontes, buffers, reamostragem e metadados antes da codificação.
* **SYNWAVE-ENCODER** (este repositório) - Os motores de codificação do SYNWAVE, desenvolvidos pelo projeto.
* **[SYNWAVE-MUX](https://github.com/JuanenRac/SYNWAVE-MUX)** - Multiplexagem conforme a norma de difusão, para FM e DAB.
* **[SYNWAVE-BROADCAST](https://github.com/JuanenRac/SYNWAVE-BROADCAST)** - Planeamento e coordenação dos serviços no ar: perfis, continuidade e comutação em falha.
* **[SYNWAVE-CONTROL](https://github.com/JuanenRac/SYNWAVE-CONTROL)** - A fronteira entre os serviços e o hardware: abstração, controladores e supervisão.
* **[SYNWAVE-FPGA](https://github.com/JuanenRac/SYNWAVE-FPGA)** - O desenho da FPGA: a parte de tempo real do caminho do sinal e as suas proteções em hardware.
* **[SYNWAVE-RF](https://github.com/JuanenRac/SYNWAVE-RF)** - Controlo de RF: perfis, permissão para emitir, dados de calibração e telemetria.
* **[SYNWAVE-RF-ANALYZER](https://github.com/JuanenRac/SYNWAVE-RF-ANALYZER)** - Aquisição e medição sobre uma amostra acoplada do sinal de saída.
* **[SYNWAVE-HARDWARE](https://github.com/JuanenRac/SYNWAVE-HARDWARE)** - Os ficheiros de desenho da placa de suporte: conversores, relógios, RF de baixo nível e encravamento.
* **[SYNWAVE-PA](https://github.com/JuanenRac/SYNWAVE-PA)** - O desenho de andares de potência FM e DAB separados, com filtros e arrefecimento.
* **[SYNWAVE-POWER](https://github.com/JuanenRac/SYNWAVE-POWER)** - O desenho das fontes, da distribuição em corrente contínua, das proteções e da ordem de arranque.
* **[SYNWAVE-FIRMWARE](https://github.com/JuanenRac/SYNWAVE-FIRMWARE)** - O firmware dos controladores dos módulos: andares de potência, fontes e supervisor auxiliar.
* **[SYNWAVE-OS](https://github.com/JuanenRac/SYNWAVE-OS)** - A imagem Linux do módulo de computação, com serviços, atualização e recuperação.
* **[SYNWAVE-INFRA](https://github.com/JuanenRac/SYNWAVE-INFRA)** - Entrega: empacotamento, assinatura, listas de componentes, instalação e reversão.
* **[SYNWAVE-TOOLS](https://github.com/JuanenRac/SYNWAVE-TOOLS)** - Ferramentas de desenvolvimento: validadores, diagnóstico, análise de registos e apoios de laboratório.
* **[SYNWAVE-TEST](https://github.com/JuanenRac/SYNWAVE-TEST)** - Simuladores, vetores de conformidade e bancadas de ensaio para todo o ecossistema.
* **[SYNWAVE-SDK](https://github.com/JuanenRac/SYNWAVE-SDK)** - Bibliotecas cliente para programas que usam a API pública do SYNWAVE.
* **[SYNWAVE-UPDATER](https://github.com/JuanenRac/SYNWAVE-UPDATER)** - Encontra, instala e atualiza os repositórios SYNWAVE num computador, um projeto de cada vez, na linha de comandos ou numa janela em oito idiomas.

## 👤 Autor

**JuanenRac (Electro Hobby 3D)** · electrohobby3d@gmail.com

## 📄 Licença

Consulte [LICENSE](LICENSE) (GPL-3.0-or-later).
