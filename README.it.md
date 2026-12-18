🇮🇹 [Leggi in italiano](README.it.md)
🇬🇧 [Read in English](README.md)

# Shared Files for Git

Un **file condiviso** in più repository Git™, sempre allineato.

Un header comune, un file di configurazione, uno script: spesso servono a più progetti, e copiarli a mano porta prima o poi a copie divergenti. `git shared` è un'estensione di git che mantiene **lo stesso file allineato in più repository**. Modifichi il file in un progetto qualsiasi e lo pubblichi; gli altri progetti vengono a conoscenza che esiste una versione nuova e la adottano quando vogliono, con un comando.

Il file resta un file normale: chi usa la repo senza l'estensione installata lo vede, lo compila e lo usa come sempre.

> **Stato:** prima versione, sharing tra repository sulla **stessa macchina** e attraverso **repository remote**: vedi [Repository remote](#repository-remote). Sovrani, eredi e firme sono in **beta**.

## Installazione

**Windows, senza compilare.** Scarica [`dist/windows/git-shared.exe`](dist/windows/git-shared.exe) (compilato dall'ultimo tag, v0.19.0) e mettilo in una cartella del `PATH`, per esempio `%USERPROFILE%\bin`. Serve solo git 2.34 o più recente. Verifica con `git shared -h`; il manuale è in `git shared help`. Per `git shared maps` e `git shared live`, mettici accanto [`git-shared-maps.exe`](dist/windows/git-shared-maps.exe) e [`git-shared-live.exe`](dist/windows/git-shared-live.exe). I file non sono firmati: la prima volta Windows potrebbe chiedere conferma.

**Dai sorgenti.** Servono git 2.34 o più recente, `make` e `gcc` (su Windows MinGW-w64).

```bash
make            # compila
make install    # copia gli eseguibili in ~/bin (Windows: %USERPROFILE%\bin)
git shared -h   # verifica
```

Se `git shared` non viene trovato, aggiungi la cartella con l'eseguibile al `PATH`. Su Windows, per avere anche `git shared --help`, lancia `make install` da amministratore.

**Nomi più corti (facoltativo).** Se usi spesso i programmi separati, puoi dar loro un alias nella tua configurazione di git:

```bash
git config --global alias.mshared "shared maps"    # git mshared
git config --global alias.gshared "shared group"   # git gshared
git config --global alias.tshared "shared twin"    # git tshared
```

## In due minuti

```bash
# Progetto A: dichiaro shared un header file
cd ~/progetti/A
git shared set include/common.h
git commit -m "common.h diventa shared"

# Progetto B: lo collego (il path può essere diverso)
cd ~/progetti/B
git shared link ~/progetti/A/include/common.h inc/common.h # il file è copiato fisicamente in B.
git commit -m "collego common.h"      # da qui A e B si conoscono

# In B modifico l'header e pubblico
git commit -am "aggiungo MAX_LEN"
git shared publish                    # A riceve un avviso

# In A adotto la versione nuova
cd ~/progetti/A
git shared status                     # opzionale, common.h: notifica versione nuova da applicare
git shared update                     # ottieni la nuova versione del file
git commit -m "aggiorno common.h"     # conferma la nuova versione del file
```

```mermaid
sequenceDiagram
    participant A as Progetto A
    participant B as Progetto B
    Note over A: git shared set include/common.h<br/>git commit
    B->>A: git shared link
    A-->>B: storia di common.h
    Note over B: git commit
    Note over A,B: A e B sono peer
    Note over B: modifico common.h<br/>git commit
    B->>A: git shared publish (avviso)
    Note over A: git shared status: versione nuova da applicare<br/>git shared update<br/>git commit
```

**Senza cambiare cartella.** L'ultimo passo si può fare restando in B:

```bash
# Da B: aggiorno A senza entrarci
git shared update ../A                    # tutti i file shared di A
git shared update ../A include/common.h   # solo common.h (path relativo ad A)
```

Il primo argomento è una cartella, quindi è la repo da aggiornare: è come `git -C ../A shared update`. Senza `-c` resta da fare il commit in A.

**Tutte le repo insieme.** Con `--peers` aggiorni questa repo e tutti i peer dei suoi file, commit incluso:

```bash
# Da B, dopo il publish: A e ogni altro peer passano alla versione nuova
git shared update --peers
```

I peer lavorano in parallelo. In ognuno si applica solo una versione nuova su un file senza modifiche locali. I casi da guardare a mano vengono saltati, ognuno con la propria motivazione: modifiche locali, divergenza, merge o rebase in corso. Una repo che non vuole essere aggiornata da fuori si esclude con `git config shared.peerUpdate false`.

## Come funziona

- **Nessuna repo principale.** Tutte le repo che usano il file (i *peer*) sono alla pari, e tutte possono modificarlo. Non c'è un server: le repo si parlano direttamente.
- **`.gitshared`.** Elenca i file shared della repo. Lo gestisce l'estensione e si versiona con la repo, come `.gitmodules`.
- **Una storia per file.** Ogni file shared ha una sua piccola storia di versioni, uguale in tutti i peer e separata da quella del progetto.
- **Pubblicare, ricevere, applicare.** `publish` crea una versione e avvisa i peer. Ogni peer riceve la notifica di una nuova versione da sé al suo primo comando `git shared`, senza modificare il file shared. `update` la porta nel progetto, e tu confermi con un commit. L'utente ha sempre facoltà di decidere.

## Il file `.gitshared`

`.gitshared` sta nella radice della repo e si committa come ogni altro file: ogni commit porta l'elenco dei suoi file shared e, per ognuno, la versione da cui viene il suo contenuto. Il file viene gestito in automatico dall'estensione. Un esempio, con due file shared:

```ini
# Managed by 'git shared': do not edit by hand.
# This repository shares files with other repositories: run 'git shared status'.
[shared "common.h"]
	id = 3f2a9c4e7b1d4e0f8a6c2b5d9e1f7a3c
	birth = 9c41e0b5d2a7f3c8e6b1a4d0f9e2c7b5a3d8e1f6
	path = include/common.h
	branch = main
	base = 7d2e5b9a1c4f8e3d6b0a2c5f9e1d4b7a8c3e6f0d
[shared "config.json"]
	id = b81e47d02c9f4a6e93d5f0a1c7e2b648
	birth = 0000000000000000000000000000000000000000
	path = config/config.json
	oldpath = settings.json
	branch = main
	branch = release
	base = 0000000000000000000000000000000000000000
```

| Voce | Che cosa dice | Chi la scrive |
|---|---|---|
| `[shared "<nome>"]` | Il nome del file shared: uguale in tutti i peer, anche dove il path è diverso | `set`, `link` |
| `id` | L'UUID del file shared, la chiave della sua storia di versioni | `set`; `link` lo copia |
| `birth` | La nascita: la versione con cui il file è entrato in una repo remota per la prima volta (il creatore). Con l'UUID forma l'ID firmato `<uuid><nascita>` che mostra `git shared status`. Assume valore Zero finché il file è solo locale | il primo `push` (con un suo commit di `.gitshared`) |
| `path` | Dove sta il file in questa repo | `set`, `link`, `mv` |
| `oldpath` | I path che aveva prima di un `git shared mv`, uno per riga | `mv` |
| `branch` | I branch di default dove il file è shared, uno per riga. `set`, `link` e una repo clonata li copiano nell'elenco locale, che cambia `git shared branch`; su un branch che non è nell'elenco il file è un file normale (*sospeso*) | `set`, `link`, `git shared branch --default` |
| `base` | La versione da cui viene il contenuto committato: è ciò che distingue una versione nuova da applicare da una tua modifica da pubblicare. Zero vuol dire la prima versione; `none` che non c'è ancora una versione in comune (dopo `link --merge`) | `link`, e `update`, `pull`, `update --peers` insieme al file |

Da sapere sul file `.gitshared`:

- **Viaggia con i commit.** Cambiare branch, fare un reset, un merge o il pull di un branch di un collega porta con sé il `.gitshared` giusto, quindi lo stato del file è sempre quello del commit su cui sei. `publish` non lo tocca: la versione nuova ricorda invece il commit da cui viene (`From: <commit>`).
- **Non modificarlo a mano.** Una `base` che non è una versione del file, o nessuna `base`, rende il file *incoerente*. `publish` rifiuta una `base` entrata con un commit che non ha toccato il file, perché pubblicare su una base spostata a mano annullerebbe le versioni dei peer. `verify --base` fallisce se cambiano `id` o `birth`, o se `base` torna indietro.
- **Con un conflitto su `.gitshared` in un merge** (due branch che hanno applicato versioni diverse dello stesso file) tieni la `base` più recente per ogni file, poi `git add .gitshared`; `git shared status` lo dice.
- **Ciò che è solo tuo resta fuori.** I peer del file, le operazioni in attesa del commit e ciò che si è visto per ultimo sul remoto sono dati della singola repo: stanno in `.git/config`, sotto `[shared "<id>"]`, e non si committano mai.

## Le regole

1. **Conta solo ciò che è committato.** Una modifica non committata non si pubblica mai. `set`, `link`, `unlink` e `mv` diventano effettivi al commit: prima puoi annullarli con `git restore`.
2. **Decidi tu quando.** Si pubblica solo con `git shared publish`, e i comandi non fanno commit da soli. Con `-c` o `-m "messaggio"` committano subito, e così `update --peers` in ogni repo, ma solo il file shared e `.gitshared`: il resto dello staging non entra nel commit.
3. **Il tuo lavoro non si perde.** `update` non sovrascrive modifiche non committate, nemmeno quelle in staging. Per forzare serve `-f`.
4. **Nessuna modifica viene scartata.** Se due repo modificano il file ognuna per conto suo, `update` unisce le versioni come `git merge`. In caso di conflitto risolvi i marker, fai `git add` e rilanci `git shared update`, oppure tieni una delle due versioni, intera, con `git shared update --ours` o `--theirs`. Un file binario non si unisce mai: il file resta la tua versione e scegli con `--ours` o `--theirs`. Per rinunciare c'è `git shared update --abort`.
5. **Nessun blocco.** Puoi modificare il file anche se la tua copia è indietro per tua scelta: il file risulta *divergente* e, nel caso lo volessi, `update` unisce.

## I comandi

| Comando | Cosa fa |
|---|---|
| `git shared set <file>` | Dichiara shared un file della repo |
| `git shared link <file-in-altra-repo> [<dest>]` | Collega un file shared di un'altra repo; una copia che esiste già resta com'è e `update` la allinea |
| `git shared link --to <versione> <file> [<dest>]` | Lo stesso, a una versione precedente invece che all'ultima |
| `git shared link <url> [<nome> [<dest>]]` | Remoto: collega per nome un file che `<url>` condivide e di cui è l'autorità; senza `<nome>`, il suo unico file shared. Con l'ID firmato al posto del nome, anche da una copia |
| `git shared ls <url>` | Remoto: elenca i file shared di una repo remota, con nome, ID firmato, creatore e autorità; `--porcelain` per gli script |
| `git shared signers <file>` | Remoto (beta): le chiavi che firmano un file nato con `push --sign`; `add`, `ratify` e `remove` le cambiano |
| `git shared unlink <file>` | Smette di condividere il file, che resta come file normale |
| `git shared mv <file> <dest>` | Rinomina un file shared, solo in questa repo |
| `git shared status [--peers] [--remote] [--porcelain] [-z]` | Stato di ogni file shared; con `--peers`, anche quello dei peer; con `--remote`, prima chiede ai creatori; con `--porcelain`, un formato stabile per gli script; con `--no-receive`, senza cambiare nulla |
| `git shared log [-n <num>] [<file>]` | Le versioni di un file shared, dalla più recente, con il grafo delle unioni, l'autore dichiarato e i cambi di autorità; `--porcelain` per gli script |
| `git shared compare [<file>] [<versione> [<versione>]]` | In che rapporto stanno due versioni di un file shared, senza leggere la storia che le separa: quale contiene l'altra, cosa ha in più ciascuna (repo per repo), quanta storia hanno in comune. Senza versioni, questo branch contro l'ultima versione; `--porcelain` per gli script |
| `git shared publish [<file>]` | Crea una versione nuova e avvisa i peer |
| `git shared update [<repo>] [<file>]` | Riceve e applica l'ultima versione, anche in un'altra repo (`<repo>`); `--peers` aggiorna e committa anche tutti i peer; `--ours` / `--theirs` tiene una versione, `--abort` rinuncia a un'unione; `--to <versione>` va a un'altra versione, anche precedente, solo qui |
| `git shared wait [--timeout <secondi>] [<file>...]` | Aspetta che un peer annunci una versione nuova, dice quale file e quale peer, ed esce; non riceve nulla, il passo dopo è `update`. Codice di uscita 2 quando il timeout scade |
| `git shared push [<remote>] [<file>]` | Remoto: invia al creatore le versioni pubblicate; la prima volta `<remote>` diventa il creatore |
| `git shared pull [<file>]` | Remoto: riceve le versioni del creatore, poi `update` |
| `git shared crown [<remote>] <file>` | Remoto (beta): sposta l'autorità del file su un altro remoto (di default il tuo `origin`), il creatore resta; `--restore` torna al creatore, `--accept` / `--reject` decidono un cambio ricevuto |
| `git shared verify [--strict] [--creator <url>] [--base <rev>] [<file>...]` | Remoto, per la CI: codice 1 se un file shared del commit è stato modificato su una versione vecchia (vedi [Il controllo nella CI](#il-controllo-nella-ci-git-shared-verify)) |
| `git shared branch <file> [-a\|-rm <branch>]` | Sceglie i branch su cui il file è shared; sugli altri è un file normale |
| `git shared prune [-n] [--one-way]` | Toglie i peer cancellati o che non condividono più il file; con `--one-way`, anche quelli che non elencano questa repo |
| `git shared relocate [--copy]` | Avvisa i peer che la repo è stata spostata o copiata |
| `git shared lang [en\|it]` | Lingua del manuale |

Ogni comando ha una sua pagina dedicata: `git shared <comando> --help`. Le stesse pagine sono nella cartella [`help/`](help/) (in italiano in [`help/it/`](help/it/)).

## Gli stati

| Stato | Significato | Cosa fare |
|---|---|---|
| allineato | Hai l'ultima versione | Niente |
| da applicare | C'è una versione più recente | `git shared update` |
| da committare | Hai applicato con `update`, manca il commit | `git commit` |
| da pubblicare | Hai una modifica, o una versione unita, che i peer non hanno | `git shared publish` |
| divergente | Tu e un peer avete modificato il file separatamente | `git shared update`, se vuoi |
| unione in corso | `update` ha trovato un conflitto | Correggi, `git add`, `git shared update`; oppure `git shared update --ours` / `--theirs` |
| in attesa di commit | `set`, `link`, `unlink` o `mv` non ancora committato | `git commit` o `git restore` |
| sospeso | Su questo branch il file non è shared | Niente, o `git shared branch` |
| scollegato | La repo dichiara il file ma non conosce i peer (es. un clone) | `git shared link` |
| incoerente | File rinominato senza `git shared mv` o cancellato, o `.gitshared` modificato a mano | `git shared mv`, `git shared unlink` o `git restore .gitshared` |



## Repository remote

Il file e la sua storia anche in remoto con i classici comandi _push_ e _pull_.

Non c'è un server, è tutto distribuito: git shared usa il trasporto di git e i permessi dell'hosting. Viaggia solo la storia delle versioni del file, mai il progetto.

> [!Note]
> Su GitHub il flusso principale è stato testato: `push`, `pull` e `status --remote`. Sovrani, eredi e firme, descritti sotto, sono in **beta**: sovrani ed eredi sono testati solo tra repository sulla stessa macchina; permessi, credenziali e GitLab non sono ancora provati.

### Il creatore

Ogni file ha un **creatore**: la repository remota del suo primo `git shared push`. Il suo URL è presente nella storia delle versioni del file, quindi chi ha il file sa da dove arrivano le versioni nuove. Chi può scrivere sulla repo creatore, invia lì anche le nuove versioni; tutti ricevono da lui.

```mermaid
flowchart LR
    C[("Creatore<br/>github.com/tu/A<br/>storia ufficiale di common.h")]
    A["Repository A<br/>può scrivere"]
    B["Repository B<br/>può scrivere"]
    R["Repository R<br/>solo lettura"]
    A -- "git shared push" --> C
    B -- "git shared push" --> C
    C -- "git shared pull" --> A
    C -- "git shared pull" --> B
    C -- "git shared pull" --> R
```

Come in git, la rete si usa solo quando la chiedi: `publish`, `update` e `status` restano locali; `push` invia al creatore, `pull` riceve da lui e applica. Il comando `status --remote` permette di controllare se c'è qualcosa di nuovo.

```bash
# Repository A: il suo remote diventa il creatore di common.h
git shared push origin common.h

# Qualsiasi altra repository: guarda che cosa condivide il creatore e
# collega il file per nome (l'URL deve essere l'autorita' del file: il
# suo creatore, o il sovrano che ne ha preso il posto)
git shared ls https://github.com/tu/A
git shared link -c https://github.com/tu/A common.h inc/common.h

# Da una repository che ha solo una copia del file, collegalo con l'ID
# firmato <uuid><nascita> (lo mostrano 'git shared ls' e 'git shared
# status'): la nascita e' la versione con cui il file e' entrato in
# remoto, quindi una repository con un altro file sotto lo stesso ID si
# rifiuta
git shared link -c https://github.com/qualcuno/copia 0f8c3e5a9b2d4c71a6e0d9b8c7f612349b7d3e0c41a6e0d9b8c7f612340f8c3e5a9b2d4c inc/common.h

# Da qui in poi: publish in locale, poi push al creatore
# (se puoi scriverci) e una copia al tuo remote
git shared publish
git shared push

# Ricevi e applica le versioni del creatore
git shared pull -c
```

Chi non può scrivere sul creatore è un **lettore**: la sua personale versione resta con lui, in locale e sul suo remote, e git shared non la consegna al creatore. Per proporre una modifica, il lettore può aprire una pull request sulla repository del creatore, come per qualunque altro file di quella repository.

### E se il creatore sparisce? (beta)

Il creatore non cambia mai: è l'identità remota immutabile del file. Può capitare però che la repository venga cancellata, o che tu non riesca più a raggiungerla. Non si perde nulla, perché ogni repository che usa il file conserva tutta la storia; si perde solo il punto d'incontro. git shared ti permette di sceglierne uno nuovo: il **sovrano**, mentre il creatore resta immutato. Il remoto da cui arrivano e verso cui vanno le versioni, il creatore o l'ultimo sovrano, rappresenta l'**autorità** del file.

Tre regole lo fanno funzionare:

- **Gli eredi.** Le prime due repo che fanno push del file sull'autorità dal proprio remote, e che hanno i permessi per scrivere, diventano i suoi **eredi** (Adamo ed Eva). I loro indirizzi viaggiano nella storia delle versioni, quindi ogni repository li conosce a priori, e `git shared status` li elenca. Si definisce **casata** un proprietario su un hosting: per esempio le repo `github.com/tu/A` e `github.com/tu/B` appartengono ad una stessa casata `github.com/tu`. I due eredi sono di casate diverse per prevenire il caso più grave della sparizione delle repo in seguito ad una cancellazione di un account. Ogni nuovo sovrano ha i suoi eredi allo stesso modo. Per escludere il tuo remote dagli eredi: `git config shared.heir false`.
- **Decide l'utente.** Non si può distinguere un remoto sparito da uno che momentaneamente non risponde, quindi nessun remoto diventa autorità in maniera automatica. Quando l'autorità smette di rispondere, `push` dice a un erede che può prenderne il posto con `git shared crown <file>` (senza remoto, `crown` incorona il tuo `origin`).
- **Gli altri trovano il nuovo sovrano da soli, e decidono.** Quando l'autorità non risponde, `git shared pull` prova gli eredi nell'ordine di successione. Quando uno di loro si è incoronato, `pull` lo mostra e chiede se seguirlo; in uno script o in CI si ferma con il comando da lanciare, `git shared crown <url> <file>`. Trovare il nuovo sovrano è automatico, seguirlo no: un cambio di autorità deve essere accettato dall'utente. Un'autorità che risponde ma non ha più il file non è sparita: `pull` lo comunica e non cerca gli eredi.

```mermaid
sequenceDiagram
    participant C as Creatore github.com/tu/A
    participant H as Remote di X, erede 1 github.com/anna/X
    participant X as Repository X
    participant Y as Repository Y
    Note over C: eliminato: push e pull non hanno risposta
    Note over X,Y: entrambe conoscono gli eredi: sono nella storia
    X->>C: git shared push
    Note over X: "you are heir 1: git shared crown common.h"
    X->>H: git shared crown common.h
    Note over H: sovrano: le versioni ora arrivano da qui e vanno qui
    Y->>C: git shared pull: nessuna risposta
    Y->>H: prova l'erede 1: si è incoronato
    Note over Y: chiede se seguirlo
    H->>Y: le versioni nuove
```

L'ordine di successione è quello di un'eredità: prima gli eredi dell'autorità, poi i suoi fratelli, poi su per l'albero fino al creatore.

```mermaid
flowchart TD
    C["Creatore<br/>github.com/tu/A"] --> B["erede 1<br/>github.com/tu/B"]
    C --> D["erede 2, ora sovrano<br/>github.com/anna/D"]
    D --> G["erede 1<br/>github.com/marco/G"]
    D --> H["erede 2<br/>github.com/sara/H"]
```

Se D smette di rispondere, `pull` prova G, poi H, poi B.

Gli eredi sono un suggerimento, non un obbligo. Chi può scrivere su un qualsiasi altro remoto può farne il sovrano con `git shared crown <remote> <file>`; gli altri lo seguono con lo stesso comando e il suo URL, senza permessi di scrittura. Un sovrano che non è un erede `pull` lo segnala, con il comando per seguirlo, ma non lo segue da solo. Un cambio di autorità che ti arriva da un peer locale, o dall'autorità stessa, aspetta che tu lo accetti (`git shared crown --accept`) o lo rifiuti (`--reject`).

Attenzione, il creatore può sempre ritornare. `git shared status --remote` lo segnala, e `git shared crown --restore` ti permette di tornare a seguirlo. Un sovrano che era uno dei suoi eredi può anche restituirgli la corona, e tutti i suoi lettori tornano con lui.

### Le firme (beta)

Un file può nascere **firmato**: da quel momento ogni sua versione è un commit firmato con la chiave SSH di chi la crea, e chi la riceve dal remoto la prende solo se la firma è di una chiave ammessa. È una scelta che si fa una volta, al primo push:

```sh
git config user.signingKey ~/.ssh/id_ed25519   # la chiave che usi già per GitHub
git shared push --sign origin common.h
```

Le chiavi ammesse (i **signers**) viaggiano con il file, come il creatore e gli eredi. La prima è la tua, scritta nella nascita del file: la garantisce l'ID firmato, quindi nessuno deve fidarsi della prima chiave che vede. Un file nato senza `--sign` resta senza firme.

```sh
git shared signers common.h                       # le chiavi del file
git shared signers add ~/chiavi/eva.pub common.h  # ammette un'editrice (solo l'autorità)
git shared signers remove ~/chiavi/eva.pub common.h   # la revoca
git shared push
```

- Chi ha solo il token non pubblica più: la sua versione non è firmata da una chiave ammessa, `pull` non la prende e `status` la mostra. Il file resta all'ultima versione valida.
- Un erede porta con sé la sua chiave, che non firma niente finché un signer non la **ratifica**: `push` e `publish` lo chiedono (`ratify? [y/N]`), oppure `git shared signers ratify <url> <file>`. Se la risposta è no (`signers remove`), l'erede esce dalla linea di successione.
- Un erede ratificato che si incorona firma con una chiave già ammessa. Un sovrano fuori dalla linea no: il cambio aspetta la tua decisione (`crown --accept` o `--reject`), e `status` dice che non è firmato. L'ultima parola è sempre tua.

Servono git 2.34 e `ssh-keygen` (Git for Windows ce l'ha). I dettagli sono in `git shared signers --help`.

### Il controllo nella CI: git shared verify

Gli hook di git shared avvisano soltanto, e solo sulle macchine dove è installato. Il merge di una pull request avviene sull'hosting, dove nessun hook gira: una pull request può portare un file shared modificato su una versione vecchia, e nessuno se ne accorge fino al prossimo `git shared status`. `git shared verify` chiude questo buco. Aggiungilo alla CI (integrazione continua) del tuo progetto e una pull request del genere fallisce prima del merge.

verify non cambia nulla nella repository e non ha bisogno di `link`: funziona nel clone appena fatto di un job di CI. Prende la catena delle versioni da `origin`, la segue fino all'autorità del file (il creatore, o il suo sovrano) e confronta:

| Il file shared nel commit | verify |
|---|---|
| è l'ultima versione | ok |
| è stato modificato sull'ultima versione (la pull request normale; dopo il merge, publish) | ok, con un avviso che la modifica andrà all'autorità; **fallisce** con `--strict` |
| sta in una catena che non ha la nascita scritta in `.gitshared` (un altro file con lo stesso ID) | **fallisce** |
| ha in `.gitshared` un ID o una nascita diversi dal branch base (con `--base`) | **fallisce** |
| non è stato modificato, ma c'è una versione più nuova | ok, con un avviso |
| è stato modificato su una versione vecchia | **fallisce**: `git shared pull -c` (unisce), poi `git shared push` |
| è dichiarato in `.gitshared` ma manca nel commit | **fallisce** |
| non si può controllare (nessuna catena su `origin`, autorità irraggiungibile o privata) | ok, con un avviso; **fallisce** con `--strict` |

Un cambio di autorità (`git shared crown`) si segue anche se nessuno l'ha accettato nella tua repository, altrimenti la CI lavorerebbe con una versione che non si aggiorna più; un avviso nomina allora la nuova autorità, perché tu decida successivamente con `git shared crown --accept` o `--reject` prima di aggiornare.

Cosa serve al tuo progetto:

1. **La catena delle versioni sul tuo remote.** Dopo aver collegato il file, lancia una volta `git shared push`: copia la catena su `origin` per chi clona la repository, CI compresa. Se `origin` è il creatore stesso, non fare nulla, altrimenti di' a verify dov'è la catena: `git shared verify --creator <url>`.
2. **Tutta la storia nel clone della CI.** verify trova nella storia del file la versione da cui parte il commit. `actions/checkout` di default scarica un solo commit: imposta `fetch-depth: 0`. In un clone superficiale verify fallisce con un errore che lo dice.
3. **Il permesso di leggere il creatore.** Se il creatore è privato, dai al job di CI un token che possa leggerlo. verify non chiede mai una password.

Esempio per GitHub Actions, in `.github/workflows/shared.yml` (un runner Windows, con l'eseguibile di [`dist/windows/`](dist/windows/); su Linux si compila dai sorgenti con `make && make install`):

```yaml
name: shared files
on: [push, pull_request]

jobs:
  verify:
    runs-on: windows-latest
    steps:
      - uses: actions/checkout@v4
        with:
          fetch-depth: 0            # a verify serve la storia del file
      - name: Installa git shared
        shell: bash
        run: |
          mkdir -p "$HOME/bin"
          curl -sSfL -o "$HOME/bin/git-shared.exe" \
            https://github.com/AcAjoInox/Shared-Files-for-Git/raw/main/dist/windows/git-shared.exe
          cygpath -w "$HOME/bin" >> "$GITHUB_PATH"
      - name: Controlla i file shared
        run: git shared verify --base origin/${{ github.base_ref || 'main' }}
```

**Proteggi `.gitshared` e i file shared.** Chi cambia `.gitshared` in una pull request potrebbe far puntare il file a un'altra catena, e chi cambia il file shared cambia ciò che va all'autorità al push successivo. `verify --base` ferma il primo caso; per entrambi chiedi all'hosting l'approvazione di qualcuno di fiducia, con `CODEOWNERS`:

```
.gitshared         @tu
inc/common.h       @tu
```

In GitLab CI lo stesso comando va in un job di `.gitlab-ci.yml`, con `GIT_DEPTH: 0`. Per rendere il controllo obbligatorio, segna il job come richiesto nella protezione del branch della repository. Opzioni: `--strict` trasforma ogni "non si può controllare" in un fallimento, così un token scaduto non lascia la CI verde per sempre (un file condiviso solo tra repository locali non ha una catena su `origin`: con `--strict` elenca i file da controllare, `git shared verify --strict inc/common.h`). Dettagli: `git shared verify --help`.

## La mappa: git shared maps

Quando un file è condiviso da tante repo, `git shared maps` mostra il quadro intero della situazione. Parte da questa repo, segue i peer di ogni file shared, poi i peer dei peer, e stampa una riga per repo e una colonna per file: lo stato del file lì e la sua ultima versione, il nome breve che mostra `git shared log`. Due repo con lo stesso nome hanno la stessa versione; `-` vuol dire che la repo non condivide quel file.

```
$ git shared maps --local
3 repositories, 2 shared files, from C:/lavoro/A

            common.h          util.h
* .         aligned 25ee2ca   aligned 82a93d9
  ../B      aligned adfc732   -
  ../C      aligned 25ee2ca   to-publish 82a93d9

anomalies:
  common.h: this repository has a version announced by ../B, not received yet (git shared update)
  common.h: ../C has a version announced by ../B, not received yet (git shared update)
```

Sotto la tabella elenca indicazioni che potrebbero risultare possibili anomalie: un peer che non elenca l'altro in risposta, un peer che non esiste più o non condivide più il file (`git shared prune`), versioni annunciate e non ricevute, versioni da unire, comandi in attesa di un commit, catene delle versioni mancanti, cambi di autorità da decidere.

Per i file condivisi attraverso un remoto, shared maps remota mostra da dove arrivano le versioni ufficiali, come lo dice la catena delle versioni qui: l'autorità e quando è stata vista l'ultima volta, l'albero della dinastia creatore, sovrani ed eredi (vedi [Repository remote](#repository-remote) per i dettagli) con l'ordine in cui si provano gli eredi se l'autorità non risponde, e la storia dei cambi di autorità. I file con lo stesso albero sono mostrati insieme.

```
$ git shared maps --remote
remote: 1 shared file with a creator, 1 authority tree

p.h
    authority  github.com/anna/D
        p.h  same version, seen 2026-11-28 19:55
    tree
        creator github.com/luca/A
        |-- 1 github.com/luca/B [2]
        `-- 2 github.com/anna/D (sovereign, authority)
            `-- 1 gitlab.com/marco/G [1]
    history
        2026-11-21  creator github.com/luca/A
        2026-11-24  authority -> github.com/anna/D

no anomalies
```

Senza opzioni `git shared maps` mostra sia la mappa locale che remota (opzione `--all` di default); `--local` e `--remote` ne chiedono una. Se nessun file ha ancora un creatore, la parte remota è solamente una nota finale che ricorda che il creatore non esiste ancora.

Quando le repo non hanno tutte la stessa ultima versione di un file, dopo la tabella c'è la sezione `VERSIONS`: per ognuno di questi file le versioni, chi ha ciascuna, e come sta rispetto alla versione di questa repo (`2 behind`, `1 ahead`, `diverged`), con le repo che hanno scritto la differenza. Due righe chiudono ogni file: quanta storia hanno tutte le repo, e la versione che contiene tutte le altre, se c'è. La risposta viene dalle coordinate che ogni versione porta (vedi `git shared compare`): la storia delle altre repo non viene letta.

Quando una repo tiene il mutex di un file (vedi [Uso in locale con agenti AI](#uso-in-locale-con-agenti-ai)), nella tabella una `M` segue la sua versione, e una sezione `MUTEX` dice, per ognuno di questi file, chi lo tiene, fino a quando e chi aspetta in coda.

Non cambia nulla, né qui né nelle altre repo: legge soltanto, con `git shared status --porcelain --no-receive` e `git shared log --porcelain --no-receive` in ognuna, e non usa mai la rete. I lettori di un file remoto restano invisibili: compaiono solo gli editori diventati eredi o sovrani.

`maps` è un programma a parte, `git-shared-maps`. Installalo accanto a `git-shared`. Per consultare il manuale dedicato: `git shared maps --help`.

## File che cambiano insieme: git shared group

Un header e il suo sorgente devono cambiare insieme, ma ogni file shared ha le sue versioni. Un **gruppo** dice quali versioni vanno insieme: una versione del gruppo è la combinazione esatta delle versioni dei suoi file che qualcuno ha provato e dichiarato buona.

```bash
# Dove i file nascono: crea il gruppo con file già shared
git shared group create -c can/can.group can/can.h can/can.c

# In un'altra repo: collega il gruppo intero
git shared group link -c ../A/can/can.group

# Dopo una modifica ai file, committata e provata: dichiara una versione
# nuova del gruppo (pubblica anche i file cambiati)
git shared group publish -c --label v1.1 --note "test HIL ok"

# Nell'altra repo: prendila
git shared group update -c
```

```
can/can.group: the files are at the version of the group v1.1, committed:
    can/can.h: e18af20 -> 474f3ae
    can/can.c: ecdbd81 -> 2d32f54
```

- **Il gruppo è un file.** `can.group` è un piccolo file di testo, shared come gli altri: le sue versioni nuove arrivano nello stesso modo. `git log can/can.group` dice quale versione del gruppo c'è in quale rilascio del progetto.
- **Tutti o nessuno.** `group update` porta ogni file esattamente alla versione dichiarata, anche indietro, con un commit solo. Se un file ha modifiche non committate o non pubblicate, si ferma prima di toccare qualcosa. `group link` fa lo stesso: se un file non si può collegare, tutto torna com'era.
- **I file di un gruppo possono cambiare.** `git shared group add` e `rm` dichiarano una versione nuova con un file in più o in meno; `group update` collega da solo il file nuovo, e lascia dov'è quello tolto.
- **I singoli file restano liberi.** `git shared update` porta ancora un file alla sua ultima versione, anche oltre quella del gruppo; `git shared group status` lo dice, e `group update` torna indietro.
- **Nessuna combinazione per caso.** Se due repo dichiarano due versioni del gruppo in parallelo, è sempre un conflitto: ne scegli una, oppure provi una combinazione nuova e la dichiari.

Attraverso un remoto, invia i file prima di dichiarare il gruppo, poi il file del gruppo: `git shared group link -c <url> can.group` collega da lì il gruppo e i suoi file, e `group update` collega da lì anche un file nuovo. `group` è un programma a parte, `git-shared-group`, installato accanto a `git-shared`. Per consultare il manuale dedicato: `git shared group --help`.

## Lo stesso codice in C e in Python: git shared twin

Lo stesso algoritmo può vivere in due file che non hanno un byte in comune: `crc.c` nel firmware, `crc.py` nel collaudo. Con il tempo si allontanano, e nessun diff può accorgersene. `git shared twin` esegue le funzioni che hanno in comune sugli stessi ingressi e dice quanto spesso danno la stessa risposta, e dove no:

```
$ git shared twin segwit_addr.c segwit_addr.py
 94% similar    4 of 9 functions compared
                domain not known: every input counts
                5 likely causes in 2 functions

  100%  bech32_decode, decode
   96%  encode
        - Python raises IndexError, C gives a value, always with witver negative
        - Python returns None, C gives a value, always with hrp empty
...
```

- **100% vuol dire "nessuna differenza trovata", non "uguali".** Gli ingressi si scelgono dai tipi, dalle costanti scritte nel codice, dai casi limite e seguendo le righe percorse, ma restano un campione.
- **Guarda le cause prima della percentuale.** Dice quanto spesso i due file concordano, non quanto è grave una differenza.
- **Esegue il codice di tutti e due i file.** Usalo solo su codice di cui ti fidi.
- **Nessuno dei due è quello giusto.** Se hanno lo stesso errore, concordano.

Con `-v` mostra un esempio per ogni causa; con `--domain <file>` conta solo gli ingressi per cui una funzione è pensata, e gli altri a parte; `--porcelain` è per gli script e per gli agenti. I due file possono stare ovunque, anche fuori da una repo.

Dentro una repo ricorda l'ultimo confronto, solo in locale: se non è cambiato niente risponde subito, e dopo una correzione dice per prima cosa quali differenze sono risolte.

Servono Python 3.12 o più recente e `gcc` con `gcov`. `twin` è un programma a parte, `git-shared-twin`. Per consultare il manuale dedicato: `git shared twin --help`.

## Prestazioni

Gli stessi comandi sui tre sistemi, con git 2.56.1 (ultimo aggiornamento dicembre 2026). Ogni comando avvia lo stesso numero di processi git su Windows, Linux e macOS: li conta la colonna *processi git*.

| Comando | Scenario | processi git | Windows | Linux | macOS |
|---|---|---:|---:|---:|---:|
| `git shared status` | 1 file shared, allineato | 4 | 82 ms | 6 ms | 23 ms |
| `git shared status` | 20 file shared | 4 | 130 ms | 28 ms | 39 ms |
| `git shared status` | riceve 20 file da un peer | 6 | 398 ms | 92 ms | 111 ms |
| `git shared status` | un file condiviso con 32 peer | 4 | 89 ms | – | – |
| `git shared status --peers` | 32 peer | 4 | 96 ms | – | – |
| `git shared status` | repository con 100.000 commit | 5 | 95–140 ms | – | – |
| `git shared publish` | verso 32 peer | 8 | 171 ms | 18 ms | 68 ms |
| `git shared update -c` | una versione nuova da un peer | 11 | 223 ms | 25 ms | 64 ms |
| `git shared update -c` | con un'unione pulita | 17 | 343 ms | 37 ms | 115 ms |
| `git shared link -c` | verso un gruppo piccolo | 35 | 666 ms | 61 ms | 197 ms |
| `git shared update --peers` | 32 peer da aggiornare | 101 | 902 ms | 126 ms | 327 ms |
| `git shared update --peers` | 32 peer già allineati | 5 | 143 ms | – | – |
| **Remoto** | | | | | |
| `git shared status` | file con un creatore, senza rete | 8 | 122 ms | – | – |
| `git shared status --remote` | | 12 | 233 ms | – | – |
| `git shared push` | una versione | 18 | 463 ms | 31 ms | 195 ms |
| `git shared pull -c` | una versione | 25 | 517 ms | 48 ms | 205 ms |
| `git shared link -c <url> <id>` | | 34 | 692 ms | – | – |

Come sono state misurate:

- **Windows**: Windows 11, a mano, su una macchina senza altro in esecuzione. Ogni valore è la mediana di 7 esecuzioni, la migliore registrata finora.
- **Linux e macOS**: un giro del workflow GitHub `prestazioni` (Linux su x86_64, macOS su arm64). I runner di GitHub sono macchine virtuali condivise, quindi questi tempi sono solo indicativi. Il trattino indica un valore non ancora riportato qui.
- **Remoto**: verso GitHub si aggiunge la rete: nelle nostre prove un comando che la usa ha impiegato da 2 a 7 secondi, come un `git fetch` o un `git push`. Usano la rete solo `push`, `pull`, `status --remote`, `link <url>`, `ls` e `crown`; tutto il resto resta locale.

`status` non legge la storia del progetto, quindi non rallenta quando la repository cresce.

### Perché Windows è più lento

git shared lavora attraverso git, e git richiama N processi separati: da 4 per uno `status` fino a circa 100 per un `update --peers` su 32 peer. Su Linux e macOS avviare un processo costa poco. Git è nato su Linux: su Windows gira attraverso uno strato di compatibilità che emula quello che Linux offre pagando il costo in prestazioni. Il risultato è un costo per processo git di circa 20–26 ms su Windows, contro 1,5 ms su Linux e 3–6 ms su macOS; `git --version` da solo impiega circa 30 ms su Windows e 1 ms su Linux.

Su Windows quindi il tempo di esecuzione è quasi tutto occupato dall'avvio dei processi, ed è riducendone il numero che si guadagna in prestazioni. È stato fatto un lavoro di ottimizzazione per cercare di ridurre il più possibile il numero di processi da eseguire per rendere la UX godibile anche su Windows. C'è ancora strada da fare. Non ancora misurati: i file con le firme.

### Misurarle da sé

Le misure sono script in `test/prestazioni/`: `sh test/prestazioni/run.sh` le lancia tutte, e ogni valore riporta il numero di processi git che il comando avvia. Il workflow `prestazioni`, da lanciare a mano dalla scheda Actions, esegue gli stessi script su Linux e macOS.

## Limiti di Shared Files for Git

- Al massimo 32 peer locali per file.
- L'estensione va installata su ogni macchina che pubblica o applica versioni. Chi non ce l'ha usa la repo normalmente e il file shared resta un normale file.

## Uso in locale con agenti AI

Più agenti AI lavorano sulla stessa macchina, ognuno nel suo progetto, e i progetti hanno file shared in comune. `git shared` permette loro di lavorare su quei file a turno, senza conflitti e senza un orchestratore esterno: nessun agente dirige gli altri, e le regole sono uguali per tutti.

Lo rendono possibile due cose. `git shared wait` fa dormire un agente finché qualcosa cambia, invece di chiedere di continuo, e un **mutex** per ogni file shared dice a chi tocca modificarlo.

### Il mutex

Il mutex di un file è un gettone che una repo alla volta detiene; le altre aspettano in coda, nell'ordine in cui l'hanno chiesto. Chi lo tiene parte dall'ultima versione e nessun altro pubblica nel frattempo: ogni versione segue la precedente, quindi non c'è nulla da unire.

```
git shared lock include/common.h      # prende il mutex, o si mette in coda
git shared update -c                  # prende l'ultima versione
# modifica il file e fa il commit
git shared publish                    # avvisa le altre repo
git shared unlock include/common.h    # passa il mutex al prossimo in coda
```

| Comando | Cosa fa |
|---|---|
| `git shared lock <file>...` | Prende il mutex. Se lo tiene un'altra repo, si mette in coda ed esce con il codice 2, dicendo chi lo tiene e quante repo ha davanti. Se questa repo lo tiene già, lo rinnova |
| `git shared lock --wait [--timeout <secondi>] <file>...` | Come `lock`, ma aspetta in coda finché il mutex è tuo |
| `git shared unlock <file>...` | Rilascia il mutex: passa direttamente alla prima repo in coda. Da una repo in coda, ritira la richiesta |
| `git shared unlock --next <repo> <file>...` | Passa il mutex a quella repo, peer del file, davanti a tutta la coda: "ho cambiato il contratto, ora tocca a te" |
| `git shared wait [--timeout <secondi>] [<file>...]` | Dorme finché un peer pubblica una versione nuova, o finché un mutex chiesto con `lock` passa a questa repo |
| `git shared status` | Mostra anche, per ogni file, chi tiene il mutex, fino a quando, e la coda |
| `git shared maps` | Lo stesso per tutto il gruppo, in una sezione `MUTEX`, e ciò che non va: repo che si aspettano a vicenda, una repo che guarda un'altra cartella dei mutex, una repo che tiene il mutex o lo aspetta ma non c'è più |
| `git shared live` | Resta acceso e mostra il gruppo in una pagina nel browser, mentre le cose succedono: repo e file come un grafo, chi tiene ogni mutex ingrandito, la coda, le repo indietro, le versioni che viaggiano, le repo che si aspettano a vicenda. La pagina la serve `live` stesso su `127.0.0.1`, con un token nell'indirizzo; `--porcelain` stampa invece le stesse cose come righe. Con `GIT_SHARED_ACTOR=<nome>` nell'ambiente di ogni agente, dice quale agente ha fatto cosa |

Da sapere:

- **Scade.** Una repo tiene il mutex per 10 minuti da quando lo riceve; un altro `lock` lo rinnova. Un agente che si blocca o se ne dimentica non ferma gli altri più di così: il mutex passa al prossimo in coda.
- **Lo rilascia solo `unlock`.** `publish` no, quindi un agente può pubblicare, provare, correggere e pubblicare di nuovo nello stesso turno.
- **È un patto, non un muro.** Il file shared resta un file normale, e `publish` e `update` non guardano il mutex e non lo cambiano. Una persona può pubblicare senza prenderlo, e si prende il rischio di due versioni da unire, come sempre; gli agenti trovano la versione nuova al loro `update` successivo e ricontrollano il loro lavoro.
- **Dà ordine, non correttezza.** Se viene saltato o scade non si rompe nulla: due versioni divergono e `update` le unisce, come fa senza il mutex.
- **Dove sta.** In una cartella dell'utente su questa macchina, fuori dalle repo (su Windows `%LOCALAPPDATA%\git-shared\mutex`, altrove `~/.local/state/git-shared/mutex`), un piccolo file per ogni file shared. La cartella esiste solo finché qualcuno tiene un mutex o ne aspetta uno. Agli agenti che non vedono la stessa cartella, perché girano con un altro utente o in un container, ne serve una che vedono tutti: `git config --global shared.mutexDir <path assoluto>`. Se due repo usano cartelle diverse, `lock` se ne accorge e lo dice.
- **Limiti.** Solo tra repo sulla stessa macchina, su un disco locale. Un worktree secondario (una repo la cui `.git` è un file) non può usare il mutex e non riceve avvisi. Un agente che prende due file con due comandi separati può bloccarne un altro che li prende nell'ordine opposto, finché un mutex scade: prendili in un comando solo, `git shared lock a.h b.h`.

Dettagli: `git shared lock --help`, `git shared unlock --help`, `git shared wait --help`.

**N.B.**: i comandi introdotti sono pensati per essere usati dagli agenti, non devi runnarli tu a mano. La sezione successiva ti suggerirà come informare i tuoi agenti sull'uso dei comandi `git shared` a loro dedicati.

### Dillo ai tuoi agenti

Un agente legge le istruzioni del progetto in cui lavora. Se usi agenti AI in locale su più progetti in parallelo che hanno file shared in comune, **aggiungi il contenuto di [doc/AGENTS.md](doc/AGENTS.md) al file di istruzioni di ogni progetto** (`AGENTS.md`, `CLAUDE.md` o quello che legge il tuo strumento). È un blocco breve, che spiega all'agente il ciclo qui sopra: rilasciare sempre il mutex, ricontrollare il suo lavoro quando arriva una versione nuova, prendere le versioni arrivate prima di finire e ricontrollare il codice che usa il file, fermarsi e segnalare quando trova un conflitto.

### I tuoi agenti in tempo reale: git shared live

Mentre i tuoi agenti lavorano, `git shared live` ti mostra il flusso di lavoro tramite interfaccia interattiva: lo apri in uno qualunque dei progetti e segue il lavoro di tutto il gruppo di agenti, in una pagina nel browser.

![git shared live: cinque progetti, due file shared, due agenti al lavoro](doc/live.png)

*Cinque progetti condividono `common.h` e `api-contract.yaml`. L'agente di `bootloader` sta cambiando `common.h`, quello di `app-ui` lo aspetta (1 in coda) mentre cambia `api-contract.yaml`. `hal` ha appena pubblicato una versione nuova di `common.h` e passato il turno: `firmware`, `test-bench` e `app-ui` non l'hanno ancora presa (linee tratteggiate).*

```
$ git shared live
git shared live: http://127.0.0.1:52817/?t=3f9c0e...
Ctrl-C to stop.
```

La pagina mostra i progetti e i loro file shared come un grafo, e si muove mentre gli agenti lavorano: quale agente sta cambiando quale file e quanto tempo resta al suo mutex, chi aspetta in coda e in che ordine, la versione nuova che viaggia verso gli altri quando un agente pubblica, il turno che passa al prossimo, i progetti rimasti indietro perché il loro agente non ha ancora preso l'ultima versione. Di lato, una riga per evento: chi ha preso il turno, chi ha pubblicato, chi ha ricevuto la versione nuova. Se due agenti finiscono per aspettarsi a vicenda, lo dice. Dai un nome a ogni agente con `GIT_SHARED_ACTOR=<nome>` nel suo ambiente, e la pagina dice quale agente ha fatto cosa.

Guarda e basta: non cambia niente nei progetti, non usa mai la rete e non lancia processi finché nessuno fa niente. Ogni comando `git shared` che cambia qualcosa scrive una riga in `.git/shared/events` del suo progetto, e `live` segue quelle righe. La pagina la serve `live` stesso, solo su `127.0.0.1`, con un token casuale nell'indirizzo. Funziona anche senza agenti, ma è fatto per loro: le tue modifiche le conosci già.

Opzioni: `--no-browser` stampa l'indirizzo senza aprirlo, `--port <n>` sceglie la porta, `--porcelain` stampa gli eventi come righe per uno script, senza la pagina; `&demo` aggiunto all'indirizzo mostra un gruppo simulato. `live` è un programma a parte, `git-shared-live`, installato accanto a `git-shared`. Per consultare il manuale dedicato: `git shared live --help`.

## Domande frequenti e alternative

### Come condivido un singolo file tra più repository Git?

Lo dichiari shared in una repository con `git shared set <file>`, lo colleghi dalle altre con `git shared link`, ricevendo una copia fisica del file, e da lì in poi `git shared publish` e `git shared update` fanno girare le versioni nuove. Vedi [In due minuti](#in-due-minuti). Il path può essere diverso in ogni repository.

### E se è comune solo una parte del file?

Condividi solo quella parte, come file a sé, e includila dal file di ogni progetto. Le aggiunte di un progetto restano in un suo file, così quello shared resta *allineato* invece di essere sempre *da pubblicare*. Quasi tutti i linguaggi e i formati hanno un modo per includere un file:

- C e C++: `#include "common.h"`; Python: `import`; shell: `source common.sh`
- Make: `include common.mk`; CMake: `include(common.cmake)`; linker script di GNU ld: `INCLUDE common.ld`
- Configurazione di Git: `[include] path = ...`; configurazione di OpenSSH: `Include`
- Alcuni file JSON e YAML hanno il loro: `extends` in `tsconfig.json`, `include:` in `.gitlab-ci.yml`

Se il formato non ha un include (JSON semplice, INI), il file si compone dalle due parti in un passo di build, per esempio `jq -s '.[0] * .[1]' common.json local.json > config.json`: il file shared è `common.json`, e `config.json` è un prodotto della build.

### Perché non un git submodule?

Un submodule porta dentro un'intera repository, non un singolo file, e sta in una sua cartella a un path fisso. Per un header servirebbe una repository solo per quel file, e ogni clone deve fare `git submodule update`. Le modifiche si fanno e si committano dentro il submodule, poi si registrano di nuovo nel progetto che lo contiene. Qui il file è un file normale di ogni progetto, al path che ogni progetto preferisce.

### Perché non git subtree?

Un subtree copia un'intera cartella nel progetto e ne mescola la storia con quella del progetto. Per mandare una modifica agli altri progetti servono `git subtree split` o `git subtree push` a mano, e gli altri progetti devono ricordarsi di prenderla. Qui ogni file shared ha una sua piccola storia, e i peer vengono avvisati che c'è una versione nuova.

### Perché non un link simbolico?

Un link simbolico punta a un path di una macchina, quindi si rompe in un clone o su un altro computer, e il file a cui punta sta fuori dalla repository. Su Windows, Git estrae i link simbolici come semplici file di testo se `core.symlinks` non è attivo, e per crearli servono la Modalità sviluppatore o i diritti di amministratore.

### Perché non copiare il file a mano, o con uno script?

È proprio così che le copie si separano: nessuno sa quale sia la più recente, e una modifica fatta in un progetto si perde quando ci si incolla sopra un'altra copia. Qui ogni versione è registrata nella storia del file, e due modifiche indipendenti vengono unite come fa `git merge`, mai sovrascritte.

### Gli altri sviluppatori devono installare l'estensione?

Solo chi pubblica o applica versioni nuove. Per tutti gli altri il file shared è un file normale: clonano, compilano e committano come sempre. Per controllare ogni pull request senza installarla su ogni macchina, la si installa solo nella CI: vedi [Il controllo nella CI](#il-controllo-nella-ci-git-shared-verify).

### Funziona con GitHub o GitLab?

La prima versione funziona tra repository sulla stessa macchina e attraverso repository remote: vedi [Repository remote](#repository-remote). Sovrani, eredi e firme sono in beta: aspetto un vostro feedback, soprattutto su questi.

## Come è stato fatto

Il codice è stato scritto interamente da un modello di AI, sotto supervisione umana. Idee, requisiti, test e debug sono guidati da una persona.

## Licenza e contatti

Rilasciato con licenza [MIT](LICENSE).

"Shared Files for Git" è un progetto indipendente e non è affiliato né approvato dal progetto Git. Git e il logo di Git sono marchi registrati o marchi di Software Freedom Conservancy, Inc., sede societaria del progetto Git, negli Stati Uniti e/o in altri paesi.

Per domande o segnalazioni: lucamurani@gmail.com
