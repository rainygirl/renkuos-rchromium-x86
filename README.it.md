# R Chromium (x86)

[English](README.md) | [日本語](README.ja.md) | **Italiano** | [한국어](README.ko.md)

Un browser web basato su Chromium per Haiku a 32 bit (i386), costruito sul
sistema di finestre nativo di Haiku, senza Qt. Renderizza siti moderni con
JavaScript (google.com, news.naver.com, news.google.co.kr), ha una barra degli
strumenti nativa con pulsanti Indietro / Avanti / Ricarica a sole icone e un
campo indirizzo, conserva segnalibri raggruppati per data e ricercabili, e si
installa sul Desktop con l'icona blu di Chromium.

Questo file e' la guida all'installazione per l'utente finale.

![Wikipedia in coreano renderizzata in R Chromium sul VAIO P](docs/screenshots/x86-wikipedia.png)

![La finestra Segnalibri, raggruppata per data](docs/screenshots/x86-bookmarks.png)


## Requisiti

- Haiku su x86 a 32 bit (testato su un Sony VAIO P: Intel Atom Z520, 2 GB di
  RAM).
- I font standard di Haiku (`NotoSans*` e `NotoSansCJKjp-VF.otf` in
  `/boot/system/data/fonts`). L'hangul viene renderizzato tramite il font CJK.
- Una build di R Chromium (il binario `content_shell` con `content_shell.pak`,
  `icudtl.dat` e `locales/` accanto). Se disponi dell'albero di build di questo
  repository e' gia' presente.

## Installazione con pkgman

Il browser gia compilato e pubblicato nel repository di pacchetti
`pkgman.rainygirl.com`, quindi non serve compilare ne clonare nulla. Su un
ibrido `x86_gcc2` (la normale installazione a 32 bit, quella del VAIO P) il
pacchetto e `rchromium_x86`, compilato con la toolchain secondaria x86:

```sh
pkgman add-repo https://pkgman.rainygirl.com/x86_gcc2
pkgman install rchromium_x86
```

Circa 200 MB: tieni altrettanto spazio libero su `/boot`. Si installa in
`/boot/system/apps/RChromium/` con il file fontconfig accanto, aggiunge
**R Chromium** a **Deskbar -> Applications** e il comando `rchromium`.
Si rimuove con `pkgman uninstall rchromium_x86`.

Se `pkgman add-repo` fallisce con `Operation not supported`, il network kit di
pkgman di quella build non sa fare TLS: usa l'indirizzo HTTP:

```sh
yes | pkgman add-repo http://pkgman.rainygirl.com/x86_gcc2
pkgman install rchromium_x86
```

## Installazione da un checkout

Sulla macchina Haiku, da un checkout di questo repository, esegui
l'installer in un passo:

```sh
sh install.sh
```

Tutto qui. Predispone il file fontconfig che manca ad Haiku, verifica il
binario del browser (riparandolo se il linker di questa macchina lo ha
danneggiato), copia R Chromium in `/boot/home/RChromium/` e mette sul Desktop
il lanciatore **R Chromium** con l'icona blu di Chromium.

Se la tua build si trova in un percorso diverso da quello predefinito, passa la
sua directory:

```sh
sh install.sh /path/to/dir/with/content_shell
```

(Produrre quella build dai sorgenti e' un lavoro separato e molto piu' lungo.
L'installer installa un binario gia' compilato.)

Per compilare dai sorgenti, vedi [BUILDING.md](BUILDING.md) (in inglese).

## Esecuzione

Fai doppio clic su **R Chromium** sul Desktop. Apre Google; digita un indirizzo
nel campo in alto e premi Invio -- un semplice host come `news.naver.com`
diventa `https://news.naver.com/`.

Da una shell:

```sh
"/boot/home/Desktop/R Chromium" https://news.naver.com/
```

## Utilizzo

- **Indietro / Avanti / Ricarica** sono i tre pulsanti a icona sulla sinistra.
  Il pulsante Ricarica diventa Interrompi mentre una pagina si sta caricando.
- **Segnalibri**: la stella (★) aggiunge la pagina corrente ai segnalibri;
  l'elenco (≡) apre la finestra Segnalibri, raggruppata per data (Oggi, Ieri,
  poi le date) con un campo di ricerca che filtra per titolo e URL mentre
  digiti. Fai doppio clic su una voce per aprirla. Aggiungere di nuovo una
  pagina la sposta in Oggi invece di duplicarla. I segnalibri sono salvati nel
  file di testo `~/config/settings/RChromium/bookmarks`, una riga
  `<secondi unix> <url> <titolo>` per segnalibro (separati da tabulazione),
  quindi sopravvivono alle reinstallazioni e possono essere modificati o
  salvati a mano.
- **Finestre**: trascina l'angolo di ridimensionamento e la pagina si
  riadatta alla nuova dimensione. Un link che apre una nuova finestra ottiene
  una finestra R Chromium separata, spostata rispetto a quella corrente.
  Chiudere una finestra chiude quella pagina; chiudere l'ultima finestra
  termina R Chromium.

## Browser predefinito

R Chromium non si rende mai da solo il browser predefinito. Per aprire in R
Chromium i link aperti da altre applicazioni (Mail, `open https://...` dal
Terminal, R oca, un link in un documento) e i file HTML, premere il pulsante
elenco (≡), scegliere **Default browser...** e **Make default**, oppure
eseguire `rchromium --default-browser on`. Scegliendolo di nuovo, **Stop
using R Chromium** (oppure `rchromium --default-browser off`) li restituisce
all'applicazione che li aveva prima o, in mancanza, a WebPositive.
`rchromium --default-browser status` stampa `on` o `off`.

Imposta l'applicazione preferita di `application/x-vnd.Be.URL.http`,
`application/x-vnd.Be.URL.https` e `text/html` su R Chromium, come farebbe
FileTypes: i link vanno al launcher (`application/x-vnd.rainygirl-RChromium`),
i file HTML a **Open in R Chromium** lì accanto
(`application/x-vnd.rainygirl-RChromium-open`), una piccola applicazione che
riceve i file inviati da Tracker e da `open` e li passa al launcher. Annota
quelle sostituite in `~/config/settings/rchromium/default-browser`. Se R
Chromium è già in esecuzione, il link si apre in una sua nuova finestra;
altrimenti R Chromium si avvia con il link.

## Profili di memoria

Il launcher legge la RAM (`sysinfo -mem`) e sceglie un profilo:

| profilo | RAM | cosa attiva il launcher |
| --- | --- | --- |
| small | sotto i 1536 MB (macchine da 1 GB) | bassa memoria con un solo processo renderer, modalità low-end, risparmio memoria |
| moderate | sotto i 2560 MB (macchine da 2 GB; il VAIO P mostra 2037 MB) | bassa memoria con due processi renderer, risparmio memoria |
| full | 2560 MB o più, o RAM sconosciuta | niente: i valori predefiniti di Chromium |

Un solo renderer risparmia la memoria di una seconda copia di V8 e Blink, ma
una pagina che si blocca o va in crash trascina con sé tutte le altre. Lo heap
JavaScript non viene ridotto oltre con `--js-flags=--max-old-space-size`: la
modalità low-end device dimensiona già V8 per 512 MB di RAM (128 MB di old
generation per renderer), e con un renderer per tutte le pagine uno heap più
piccolo farebbe fallire le pagine grandi.

`memory_profile=small`, `moderate`, `full` o `auto` (predefinito) in
`~/config/settings/rchromium/launcher.conf`, oppure `RCH_MEMORY_PROFILE`,
sceglie il profilo a mano. `low_memory`, `low_end` e `memory_saver` impostati
a `on` o `off` prevalgono sulla scelta del profilo, e uno switch dato sulla
riga di comando prevale su quello del launcher, che allora toglie il proprio
(`--disable-low-end-device-mode` toglie `--enable-low-end-device-mode`). Tutte
le impostazioni, con commenti, sono in `launcher.conf.example` accanto al
launcher (`/boot/system/apps/RChromium/launcher.conf.example`): copiatelo in
`launcher.conf` e togliete il `#` dalle righe che volete.

Per vedere cosa sceglie il launcher e perché, senza avviare il browser:

```
$ RCH_DRY_RUN=1 rchromium
# profile: moderate (RAM 2037 MB, below 2560 MB)
# low_memory: on (profile moderate)
# low_end: on (CPU: 2 Intel Atom™ Z520, revision 106c2 running at 1333MHz)
# memory_saver: on (profile moderate)
# memory_pressure: 30,20 (memory saver)
# discard_after_min: 2 (memory saver)
--enable-features=NetworkServiceInProcess2
...
```

`sh tests/launcher-test.sh` in questo repository prova le scelte del launcher
con un `sysinfo` finto (1 GB, 2 GB, 4 GB, RAM sconosciuta; impostazioni e
switch della riga di comando) su qualsiasi macchina con `bash`.

## Modalità a bassa memoria

Nei profili small e moderate (meno di 2,5 GB di RAM; il VAIO P ne ha 2), il launcher
aggiunge gli switch di Chromium 114 `--enable-low-end-device-mode`,
`--disable-site-isolation-trials`, `--renderer-process-limit=2`,
`--enable-features=NetworkServiceInProcess2` e
`--disable-features=SpareRendererForSitePerProcess,BackForwardCache` (nel
profilo small `--renderer-process-limit=1`). Sul
VAIO P, con le stesse tre pagine aperte, la memoria usata dal sistema cresce di
371/327 MB invece di 433/471 MB, con 4 processi invece di 9-11. In cambio
l'isolamento dei siti è spento, più pagine condividono due renderer e il limite
dello heap JavaScript scende a 139 MB. I dettagli sono nel README inglese,
"Low-memory mode".

Scrivete `low_memory=on`, `off` o `auto` (predefinito) in
`~/config/settings/rchromium/launcher.conf`, oppure impostate
`RCH_LOW_MEMORY=1` / `0` all'avvio.

Nel profilo small, su un Atom, o con al massimo due CPU logiche sotto i 2 GHz, il launcher
aggiunge anche `--disable-smooth-scrolling` e `--force-prefers-reduced-motion`
("Low-end mode" nel README inglese): sul VAIO P una pagina di prova con
animazioni che rispettano `prefers-reduced-motion` passa da 9,3 a 29,3
fotogrammi al secondo e dal 179% al 133% di CPU. `low_end=on`, `off` o `auto`
(predefinito) in `launcher.conf`, oppure `RCH_LOW_END=1` / `0`.

## Avviso di aggiornamento

All'avvio il launcher controlla in background, al massimo una volta al giorno,
se il repository ha un `rchromium_x86` più recente, e in tal caso mostra una
notifica. Aggiornate con R AppMarket o con `pkgman update rchromium_x86`.
L'avvio non rallenta (il controllo parte 30 secondi dopo) e senza rete non
compare nulla. Per spegnerlo scrivete `update_check=off` in `launcher.conf` o
impostate `RCH_UPDATE_CHECK=0`.

## Avviso di memoria scarsa

Mentre R Chromium è aperto, il launcher controlla la memoria libera ogni 20
secondi (`sysinfo -mem`). Quando ne restano meno di 256 MB compare una
notifica, così potete chiudere qualche finestra prima che il sistema resti
senza memoria. Avvisa una volta, e di nuovo solo dopo che la memoria libera è
risalita sopra una volta e mezza il limite. Il controllo termina con il
browser e occupa meno di 1 MB.

Scrivete `memory_warning=off` in `~/config/settings/rchromium/launcher.conf`
per spegnerlo, o `memory_warning_mb=400` per un altro limite in MB; per un
solo avvio, `RCH_MEMORY_WARNING=0` e `RCH_MEMORY_WARNING_MB=<MB>`.

## Memoria scarsa

Quando la memoria libera scarseggia, R Chromium ne libera da solo, come fa
Chrome:

- Sotto il 25 % della RAM libera (circa 510 MB sui 2 GB del VAIO P), le pagine
  lasciano ciò che possono ricostruire: immagini e font in cache, la
  spazzatura di JavaScript.
- Sotto il 12 % (circa 245 MB sul VAIO P) scarica anche la finestra rimasta più a
  lungo in secondo piano, se non è stata usata da almeno 5 minuti: la pagina
  viene chiusa per liberarne la memoria, la finestra resta, il suo titolo
  dice "(unloaded to free memory)" e una notifica indica la pagina. Tornate
  alla finestra e la pagina si ricarica (il contenuto dei moduli e la
  posizione di scorrimento vanno persi, come in Chrome). Non scarica mai la
  finestra che state usando, una pagina che riproduce audio o una ancora in
  caricamento, e scarica al massimo una finestra ogni 30 secondi.

```
memory_pressure=30,15    # in launcher.conf: percentuale di RAM libera (predefinito 25,12)
memory_pressure=off      # nessuna gestione della pressione di memoria
discard_after_min=10     # scarica solo finestre inutilizzate da 10 minuti (predefinito 5)
discard_after_min=off    # libera le cache, ma non scarica mai una finestra
```

`RCH_MEMORY_PRESSURE` e `RCH_DISCARD_AFTER_MIN` fanno lo stesso per un solo
avvio. Le web app installate usano i valori predefiniti. Sono le stesse
impostazioni della build 154 per arm64 e x86_64.

Il **risparmio memoria** scarica prima le finestre inattive. Si attiva da solo
nei profili small e moderate: le cache vengono liberate sotto il 30 % di RAM
libera (circa 610 MB sul VAIO P) e una finestra in secondo piano da 2 minuti
può essere scaricata sotto il 20 % (circa 405 MB), invece di 25 %, 12 % e
5 minuti. `memory_pressure` e `discard_after_min`, se li impostate,
prevalgono.

```
memory_saver=on          # in launcher.conf: anche con 2,5 GB di RAM o più
memory_saver=off         # 25,12 e 5 minuti
memory_saver=auto        # attivo nei profili small e moderate (predefinito)
```

`RCH_MEMORY_SAVER=1` / `0` fa lo stesso per un solo avvio. Il risparmio
memoria di Chrome (`HighEfficiencyMode`, con le impostazioni
`performance_tuning.high_efficiency_mode` in `Local State`) è una policy del
livello `chrome/` di Chrome, che questo browser, basato su `content_shell`,
non ha: qui nessuno leggerebbe quelle impostazioni, quindi il launcher non
modifica il profilo.

## Uso del disco

Le cache del browser restano entro un limite adatto al disco: 64 MB se il
volume che contiene il profilo ha meno di 4 GB liberi, altrimenti 256 MB.
Quando le cache di pagine, script e GPU insieme superano il doppio del
limite, il launcher le svuota prima di avviare il browser (Chromium 114 non
accetta una dimensione della cache, quindi il limite si mantiene così; sul
VAIO P il controllo richiede meno di un secondo).

```
disk_cache_mb=128        # in launcher.conf: un limite fisso in MB
disk_cache_mb=auto       # 64 o 256 MB in base allo spazio libero (predefinito)
disk_cache_mb=off        # nessun limite
```

`RCH_DISK_CACHE_MB=<MB>` fa lo stesso per un solo avvio.

Per liberare spazio subito, chiudi tutte le finestre di R Chromium (e le web
app installate) ed esegui

```sh
rchromium --clean-profile
```

Cancella le cache del profilo in `~/config/settings/RChromium` (o nella
directory indicata dopo il comando) -- cache di pagine, script e GPU, cache
dei service worker e file blob rimasti -- e dice quanto spazio ha liberato:

```
Cleaned the caches in /boot/home/config/settings/RChromium:
  Cache: 7 MB
  Code Cache: 194 KB
  GPUCache: 562 KB
  DawnCache: 562 KB
  blob_storage: 12 KB
Freed 8 MB. Cookies, history, bookmarks, site data and settings are untouched.
```

Cookie, cronologia, segnalibri, dati dei siti, estensioni e impostazioni non
vengono toccati. Mentre R Chromium è in esecuzione non cancella nulla e lo
dice.

## Limiti noti

- **Lo storage web non persiste tra un avvio e l'altro.** Cookie, localStorage
  e login ai siti durano una sola sessione. E' voluto (il browser tiene lo
  storage in memoria); i segnalibri non ne sono influenzati.
- **Le pagine pesanti sono lente sull'Atom.** news.naver.com si carica in
  1,5-2,5 s; news.google.co.kr richiede 6-8 s perche' il suo JavaScript e'
  limitato dalla CPU sul core a 1,33 GHz. E' l'hardware, non un bug.
- Le pagine sono renderizzate via software (Haiku non ha GL utilizzabile da
  Chromium), per questo il lanciatore passa `--disable-gpu`.
- **Sul Sony VAIO P i video sono decodificati in hardware:** l'H.264 passa dal
  decoder video del chipset GMA500, e YouTube va a 360p. Il pacchetto installa
  anche `msvdx_firmware`, il firmware Intel per quel decoder, ridistribuito
  senza modifiche secondo la licenza Intel (il suo `COPYING` e' in
  `/boot/system/documentation/packages/msvdx_firmware`). Sulle altre macchine,
  e per VP9 o AV1, i video sono decodificati via software. `RCH_MSVDX=0`
  disattiva il percorso hardware.
- Questo e' un port non ufficiale di Chromium 87. Non riceve gli aggiornamenti
  di sicurezza upstream secondo il calendario di Chromium; non usarlo per
  account sensibili.

## Risoluzione dei problemi

- **L'installer dice "embedded blob verification FAILED -- not installing".**
  Il binario indicato e' l'output di un link danneggiato (il linker di questa
  macchina puo' corrompere parte di V8). Installa invece da una build
  verificata -- `/boot/home/content_shell.last-good` lo e' sempre -- oppure
  ricompila con lo script di link verificato (`docs/history/2026-08-chromium87-setup-and-status.md`).
- **Il testo non appare / il browser si chiude appena una pagina mostra del
  testo.** `/boot/home/rchromium-fonts.conf` manca o non e' leggibile. Riesegui
  l'installer, oppure copia a mano `assets/rchromium-fonts.conf` in quel
  percorso.
- **La pagina resta vuota subito dopo l'avvio.** Assicurati di averlo avviato
  dal lanciatore sul Desktop o con i flag del lanciatore;
  `--disable-gpu-compositing` in particolare e' obbligatorio su questo backend.
- **Verifica che sia privo di Qt:** `readelf -d /boot/home/RChromium/content_shell | grep NEEDED`
  elenca `libbe.so` e simili e nessuna `libQt5*`.

## Estensioni

Le estensioni di Chrome (Manifest V3) si caricano dalla cartella `Extensions` del
profilo, `~/config/settings/RChromium/Extensions`, una cartella per estensione
non compressa; `--load-extension=<dir>` ne carica una per una sola esecuzione.
Ogni estensione con un'azione ha un pulsante nella barra degli strumenti con il
suo badge; un clic apre il suo popup in una piccola finestra. Funzionano `tabs`,
`action`, `webNavigation`, `declarativeNetRequest`, `storage`, `scripting`, gli
script di contenuto e `chrome.cookies` (dalla revisione -26). I font per
l'arabo e per le emoji a colori sono nel pacchetto.

Le pagine sono disegnate in processi propri, che rinunciano ai privilegi di root
prima di toccare il contenuto web: una pagina compromessa non può scrivere i tuoi
file, ma non è una sandbox completa.

## Contributori

- [idumych](https://github.com/idumych) -- estensioni, sandbox dei renderer,
  multiprocesso, font per l'arabo e le emoji a colori (scritti per le versioni
  arm64 e x86_64, Chromium 154, e portati in questa)

## Dichiarazione sull'uso dell'IA

Questo programma e' stato scritto con Claude.
