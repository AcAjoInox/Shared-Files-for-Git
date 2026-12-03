#!/bin/sh
# t0052-firme.sh - D-133: le firme. "git shared push --sign" fa nascere il
# file firmato; ogni versione e' firmata con la chiave SSH dell'utente; chi
# riceve dal remoto prende solo le versioni firmate da una chiave ammessa
# (voce "signers"); gli eredi entrano con una chiave pending che un signer
# ratifica; "git shared signers" mostra e cambia le chiavi.
#
# Repo "remote" bare in $TRASH/srv/<casata>/<nome>.git (tutti possono
# scrivere: e' un path locale, come chi ha un token):
#   luca/A   il creatore      anna/B   erede      paolo/D  erede rifiutato
#   xavier/X chi ha un token ma non una chiave ammessa
# Repo locali: A (Luca), B (Anna), D (Paolo), E (Eva, editrice senza
# remote), X (Xavier), R (lettore).

. "$(dirname "$0")/lib.sh"

if ! command -v ssh-keygen >/dev/null 2>&1; then
	skip "firme" "manca ssh-keygen"
	done_testing
	exit 0
fi

tip() {
	git -C "$TRASH/$1" rev-parse -q --verify "refs/shared/$ID"
}
srv() { # <casata/nome>: URL della repo remota
	printf '%s' "$SRVROOT/$1.git"
}
srv_tip() {
	git --git-dir="$TRASH/srv/$1.git" rev-parse -q --verify "refs/shared/$ID"
}
entry() { # <repo> <versione> <voce>
	git -C "$TRASH/$1" cat-file blob "$2:$3" 2>/dev/null
}
key() { # <nome>: la chiave pubblica, "<tipo> <base64>"
	cut -d' ' -f1,2 "$TRASH/keys/$1.pub"
}
# newkey <nome>: una chiave senza passphrase
newkey() {
	ssh-keygen -q -t ed25519 -N "" -C "$1" -f "$TRASH/keys/$1"
}
# usekey <nome>: la repo corrente firma con quella chiave
usekey() {
	git config user.signingKey "$TRASH/keys/$1"
}
# signed_by <repo> <versione> <nome>: stampa G se la versione e' firmata
# da quella chiave
signed_by() {
	printf 'x %s\n' "$(key "$3")" >"$TRASH/allowed"
	git -C "$TRASH/$1" -c gpg.ssh.allowedSignersFile="$TRASH/allowed" \
		log -1 --format=%G? "$2"
}
# member <nome> <chiave> [<casata/nome del suo origin>]: collegato al
# creatore, con la sua chiave
member() {
	make_repo "$1"
	cd "$TRASH/$1" || exit 1
	put o.txt o
	usekey "$2"
	git shared link -c "$A" "$SID" >/dev/null 2>&1
	if [ -n "$3" ]; then
		git remote add origin "$(srv "$3")"
	fi
}
# edit <testo>: modifica p.h, committa, pubblica
edit() {
	printf '%s\n' "$1" >>p.h
	git commit -q -am "$1" 2>/dev/null
	git shared publish >/dev/null 2>&1
}

mkdir -p "$TRASH/keys"
for K in luca luca2 anna paolo eva xavier; do
	newkey "$K"
done
for R in luca/A anna/B paolo/D xavier/X; do
	mkdir -p "$TRASH/srv/${R%/*}"
	git init -q --bare -b main "$TRASH/srv/$R.git"
done

# --- nascita firmata ----------------------------------------------------------------
make_repo A
cd "$TRASH/A" || exit 1
git remote add origin "$TRASH/srv/luca/A.git"
SRVROOT=$(dirname "$(dirname "$(git remote get-url origin)")")
A=$(srv luca/A)
B=$(srv anna/B)
D=$(srv paolo/D)
X=$(srv xavier/X)
printf 'l1\n' >p.h
git add p.h
git commit -q -m p.h
git shared set -c p.h >/dev/null
ID=$(shared_id p.h)

run git shared push --sign origin p.h
expect_rc "--sign senza chiave: errore" 1
expect_err "--sign senza chiave: lo dice" "no signing key"
expect_eq "--sign senza chiave: nessun creatore" "$(srv_tip luca/A)" ""

usekey luca
run git shared push --sign origin p.h
expect_rc "push --sign: codice 0" 0
expect_out "push --sign: lo dice" "p.h: signed file"
T1=$(tip A)
expect_eq "la nascita ha la voce signers" "$(entry A "$T1" signers)" \
	"$(printf '%s\tratified\t%s' "$A" "$(key luca)")"
expect_eq "la nascita e' firmata da Luca" "$(signed_by A "$T1" luca)" "G"
SID=$(sid "$A" "$ID")

run git shared signers p.h
expect_rc "signers: codice 0" 0
expect_out "signers: la chiave di Luca" "$(printf 'ratified\t%s\t%s' "$A" "$(key luca)")"

run git shared push --sign origin p.h
expect_rc "--sign su un file che ha gia' un creatore: errore" 1
expect_err "--sign dopo la nascita: lo dice" "at the first push"

edit l2
T2=$(tip A)
expect_eq "una versione nuova porta la voce signers" "$(entry A "$T2" signers)" \
	"$(entry A "$T1" signers)"
expect_eq "una versione nuova e' firmata" "$(signed_by A "$T2" luca)" "G"
expect_ok "push della versione firmata" git shared push

# --- un file senza firme resta senza ------------------------------------------------
printf 'n1\n' >n.h
git add n.h
git commit -q -m n.h
git shared set -c n.h >/dev/null
git shared push origin n.h >/dev/null 2>&1
NID=$(shared_id n.h)
expect_eq "senza --sign nessuna voce signers" \
	"$(entry A "$(git rev-parse "refs/shared/$NID")" signers)" ""
run git shared signers n.h
expect_out "signers di un file senza firme" "n.h: no signatures"
run git shared signers add "$(key anna)" n.h
expect_rc "signers add su un file senza firme: errore" 1
expect_err "signers add su un file senza firme: lo dice" "has no signatures"

# --- il lettore -----------------------------------------------------------------------
member R anna
expect_eq "link di un file firmato" "$(tip R)" "$T2"
cd "$TRASH/A" || exit 1
edit l3
git shared push >/dev/null 2>&1
T3=$(tip A)
cd "$TRASH/R" || exit 1
run git shared pull -c
expect_rc "pull di una versione firmata: codice 0" 0
expect_eq "pull di una versione firmata: T avanza" "$(tip R)" "$T3"
expect_eq "pull: nessuna versione segnata" "$(git config "shared.$ID.unsigned")" ""

# --- chi ha solo il token --------------------------------------------------------------
member X xavier xavier/X
git config shared.heir false
edit rubato
TX=$(tip X)
run git shared push
expect_rc "push con una chiave non ammessa: errore" 1
expect_err "push con una chiave non ammessa: lo dice" "not signed by an admitted key"
expect_eq "push con una chiave non ammessa: nulla sul creatore" "$(srv_tip luca/A)" "$T3"
# con git, senza git shared: il token basta
git push -q "$A" "refs/shared/$ID:refs/shared/$ID" 2>/dev/null
expect_eq "con git push la versione arriva sul creatore" "$(srv_tip luca/A)" "$TX"

cd "$TRASH/R" || exit 1
run git shared pull -c
expect_err "pull: la versione non firmata si dice" "is not signed by an admitted key"
expect_eq "pull: T non avanza sulla versione non firmata" "$(tip R)" "$T3"
expect_eq "pull: il file non cambia" "$(cat p.h)" "$(printf 'l1\nl2\nl3')"
expect_eq "pull: la versione e' ricordata" "$(git config "shared.$ID.unsigned")" "$TX"
run git shared status
expect_out "status: la nota" "is not signed by an admitted key: not taken"
run git shared status --porcelain
expect_out "status --porcelain: unsigned" "unsigned $ID $TX"

# una versione senza firma del tutto (nessuna chiave) fa lo stesso
make_repo R2
cd "$TRASH/R2" || exit 1
put o.txt o
run git shared link -c "$A" "$SID"
expect_rc "link da un'autorita' con una versione non firmata: errore" 1
expect_err "link: lo dice" "are not signed by the admitted keys"

# Luca rimette a posto il creatore (git, a mano) e va avanti
cd "$TRASH/A" || exit 1
git push -q --force "$A" "refs/shared/$ID:refs/shared/$ID" 2>/dev/null
edit l4
git shared push >/dev/null 2>&1
T4=$(tip A)
cd "$TRASH/R" || exit 1
run git shared pull -c
expect_rc "dopo la riparazione: pull, codice 0" 0
expect_eq "dopo la riparazione: T avanza" "$(tip R)" "$T4"
expect_eq "dopo la riparazione: niente piu' ricordato" \
	"$(git config "shared.$ID.unsigned")" ""

# --- eredi: iscrizione con chiave pending, ratifica ---------------------------------
member B anna anna/B
run git shared push
expect_rc "iscrizione di Anna: codice 0" 0
expect_out "iscrizione di Anna: erede" "is now heir 1"
TB=$(srv_tip luca/A)
expect_eq "la chiave di Anna e' pending" "$(entry B "$TB" signers)" \
	"$(printf '%s\tratified\t%s\n%s\tpending\t%s' "$A" "$(key luca)" "$B" "$(key anna)")"
expect_eq "l'iscrizione e' firmata da Anna" "$(signed_by B "$TB" anna)" "G"

cd "$TRASH/R" || exit 1
run git shared pull -c
expect_eq "il lettore prende l'iscrizione" "$(tip R)" "$TB"
expect_no_err "il lettore: l'iscrizione vale" "not signed"

cd "$TRASH/B" || exit 1
edit anna1
run git shared push
expect_rc "contenuto di un erede non ratificato: errore" 1
expect_err "contenuto di un erede non ratificato: lo dice" "not yet ratified"
expect_eq "contenuto di un erede non ratificato: nulla parte" "$(srv_tip luca/A)" "$TB"

cd "$TRASH/A" || exit 1
git shared pull -c >/dev/null 2>&1
run git shared push
expect_err "push di un signer senza terminale: avvisa delle chiavi in attesa" \
	"waiting to be ratified"
run git shared signers ratify "$B" p.h
expect_rc "signers ratify: codice 0" 0
expect_out "signers ratify: lo dice" "p.h: signers updated"
expect_ok "push della ratifica" git shared push
TR=$(srv_tip luca/A)
expect_eq "la chiave di Anna e' ratified" "$(entry A "$TR" signers)" \
	"$(printf '%s\tratified\t%s\n%s\tratified\t%s' "$A" "$(key luca)" "$B" "$(key anna)")"

cd "$TRASH/B" || exit 1
run git shared pull -c
expect_rc "Anna unisce la ratifica: codice 0" 0
git shared publish >/dev/null 2>&1
run git shared push
expect_rc "contenuto di un erede ratificato: codice 0" 0
TB2=$(srv_tip luca/A)
cd "$TRASH/R" || exit 1
run git shared pull -c
expect_rc "il lettore prende la versione di Anna: codice 0" 0
expect_eq "il lettore prende la versione di Anna" "$(tip R)" "$TB2"
expect_no_err "la versione di Anna vale" "not signed"

# --- la ratifica negata: l'erede esce con la sua chiave ------------------------------
member D paolo paolo/D
run git shared push
expect_out "iscrizione di Paolo: erede" "is now heir 2"
cd "$TRASH/A" || exit 1
git shared pull -c >/dev/null 2>&1
run git shared signers remove "$D" p.h
expect_rc "signers remove di una chiave pending: codice 0" 0
git shared push >/dev/null 2>&1
TD=$(srv_tip luca/A)
expect_eq "Paolo non e' piu' tra gli eredi" "$(entry A "$TD" heirs)" \
	"$(printf '%s\t%s' "$A" "$B")"
case "$(entry A "$TD" signers)" in
*"$(key paolo)"*) not_ok "la chiave di Paolo e' uscita" ;;
*) ok "la chiave di Paolo e' uscita" ;;
esac
cd "$TRASH/R" || exit 1
run git shared pull -c
expect_eq "il lettore prende la rimozione" "$(tip R)" "$TD"
run git shared status
expect_no_out "il lettore: nessuna nota sull'erede tolto" "removes heir"

# --- signers add / remove: solo l'autorita' --------------------------------------------
cd "$TRASH/B" || exit 1
git shared pull -c >/dev/null 2>&1
run git shared signers add "$TRASH/keys/eva.pub" p.h
expect_rc "signers add di chi non e' l'autorita': errore" 1
expect_err "signers add di chi non e' l'autorita': lo dice" \
	"only a key of the authority in charge"

cd "$TRASH/A" || exit 1
run git shared signers add "not a key" p.h
expect_rc "signers add con una chiave che non lo e': errore" 1
expect_err "signers add con una chiave che non lo e': lo dice" "is not an SSH public key"
run git shared signers add "$TRASH/keys/eva.pub" p.h
expect_rc "signers add: codice 0" 0
run git shared signers add "$(key eva)" p.h
expect_rc "signers add due volte: errore" 1
expect_err "signers add due volte: lo dice" "already among the signers"
run git shared signers add --owner "$A" "$(key luca2)" p.h
expect_rc "signers add --owner: seconda chiave dell'autorita'" 0
git shared push >/dev/null 2>&1
run git shared signers p.h
expect_out "signers: la chiave di Eva, senza URL" \
	"$(printf 'ratified\t-\t%s' "$(key eva)")"
expect_out "signers: la seconda chiave di Luca" \
	"$(printf 'ratified\t%s\t%s' "$A" "$(key luca2)")"

member E eva
edit eva1
run git shared push
expect_rc "push di un'editrice ammessa: codice 0" 0
TE=$(srv_tip luca/A)
cd "$TRASH/R" || exit 1
run git shared pull -c
expect_eq "il lettore prende la versione di Eva" "$(tip R)" "$TE"

cd "$TRASH/A" || exit 1
git shared pull -c >/dev/null 2>&1
run git shared signers remove "$(key eva)" p.h
expect_rc "signers remove (revoca): codice 0" 0
git shared push >/dev/null 2>&1
TV=$(srv_tip luca/A)
cd "$TRASH/E" || exit 1
git shared pull -c >/dev/null 2>&1
edit eva2
run git shared push
expect_rc "push dopo la revoca: errore" 1
expect_err "push dopo la revoca: lo dice" "not signed by an admitted key"
git push -q "$A" "refs/shared/$ID:refs/shared/$ID" 2>/dev/null
cd "$TRASH/R" || exit 1
run git shared pull -c
expect_eq "il lettore non prende la versione della chiave revocata" "$(tip R)" "$TV"
cd "$TRASH/A" || exit 1
git push -q --force "$A" "refs/shared/$ID:refs/shared/$ID" 2>/dev/null

# la seconda chiave dell'autorita' firma; l'ultima non si toglie
git config user.signingKey "$TRASH/keys/luca2"
run git shared signers remove "$(key luca)" p.h
expect_rc "togliere la prima chiave dell'autorita' con la seconda: codice 0" 0
run git shared signers remove "$(key luca2)" p.h
expect_rc "togliere l'ultima chiave dell'autorita': errore" 1
expect_err "togliere l'ultima chiave dell'autorita': lo dice" "last key of the authority"
git shared push >/dev/null 2>&1
TL=$(srv_tip luca/A)
cd "$TRASH/R" || exit 1
run git shared pull -c
expect_eq "il lettore prende il cambio delle chiavi" "$(tip R)" "$TL"

# --- un sovrano fuori dalla linea: decide l'utente, con l'avviso forte ---------------
member X2 xavier xavier/X
git config shared.heir false
run git shared crown --yes origin p.h
expect_rc "chi ha il token si incorona: codice 0" 0
expect_eq "chi ha il token: il vecchio creatore ha la sua versione" \
	"$(srv_tip luca/A)" "$(srv_tip xavier/X)"
cd "$TRASH/R" || exit 1
run git shared pull -c
expect_eq "sovrano non firmato: T non avanza" "$(tip R)" "$TL"
run git shared status
expect_out "sovrano non firmato: il cambio e' da decidere" "$X"
expect_out "sovrano non firmato: l'avviso forte" "NOT signed by an admitted key"

# --- l'erede ratificato che si incorona: la firma vale -------------------------------
cd "$TRASH/A" || exit 1
git push -q --force "$A" "refs/shared/$ID:refs/shared/$ID" 2>/dev/null
cd "$TRASH/B" || exit 1
git shared pull -c >/dev/null 2>&1
run git shared crown --yes origin p.h
expect_rc "l'erede si incorona: codice 0" 0
TC=$(srv_tip anna/B)
expect_eq "l'incoronazione e' firmata da Anna" "$(signed_by B "$TC" anna)" "G"
make_repo R3
cd "$TRASH/R3" || exit 1
put o.txt o
run git shared link -c "$B" "$SID"
expect_rc "link dalla sovrana, catena firmata fino in fondo: codice 0" 0
expect_eq "link dalla sovrana: la sua versione" "$(tip R3)" "$TC"

done_testing
