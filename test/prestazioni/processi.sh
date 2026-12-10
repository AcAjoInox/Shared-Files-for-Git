#!/bin/sh
# processi.sh - controlla i processi git di ogni misura contro un limite
# fisso, scritto qui sotto. E' il controllo che regge anche sulla CI: i
# processi non dipendono dal carico della macchina, i tempi si'.
#
#   sh test/prestazioni/processi.sh [-t] [<file .grezzo>]
#
#   <file .grezzo>  le righe RIS di un giro di run.sh (default: l'ultimo
#                   in risultati/)
#   -t              tutte le misure con un limite devono esserci: una
#                   che manca (uno script p*.sh fermato a meta') e' un errore
#
# Stampa una tabella markdown (la CI la mette nel riassunto del giro) e
# esce con 1 se una misura ha avuto un errore, ha superato il limite o,
# con -t, manca. Una misura sotto il limite e' segnalata ma non e' un
# errore: e' il momento di abbassare il limite.
#
# I limiti valgono per le dimensioni di default di run.sh (MOLTI=20,
# GRUPPO=32, STORIA=10000): la chiave e' id + nome, e il nome contiene le
# dimensioni. Con altre dimensioni la misura risulta "senza limite".
# Quando un cambio del codice cambia i processi, si aggiorna qui, nello
# stesso commit.

cd "$(dirname "$0")" || exit 1

tutte=0
if [ "$1" = -t ]; then
	tutte=1
	shift
fi
grezzo=${1:-$(ls risultati/*.grezzo 2>/dev/null | tail -n 1)}
[ -f "$grezzo" ] || { echo "nessun giro: lanciare run.sh"; exit 1; }

# id <tab> nome <tab> processi al massimo (codice 545c6f0)
limiti() {
	cat <<'EOF'
P00	riferimento: git --version	0
P01	status, nessun file shared (avvio)	3
P02	status, 1 file allineato	4
P03	status --porcelain, 1 file allineato	4
P04	status, 20 file allineati	4
P16	status che riceve 20 file da un peer	6
P05	status che riceve una versione	6
P06	status, 1 file da applicare	5
P07	update -c, 1 versione da 1 peer	11
P08	publish verso 1 peer	9
P09	update -c con unione pulita	17
P15	publish dopo update e modifica (controllo 2)	11
P10	set -c di un file	20
P11	link -c a un gruppo piccolo	35
P12	git commit in una repo con file shared	1
P13	git switch (hook post-checkout)	4
P14	log, catena di p.h dopo P05-P09	6
P21	publish verso 32 peer	8
P22	update --peers, 32 peer da aggiornare	101
P23	update --peers, 32 peer gia' allineati	5
P24	status, file con 32 peer	4
P25	status --peers, 32 peer	4
P26	status di un peer che riceve	7
P31	status allineato, 10000 commit	4
P32	status da applicare, 10000 commit	5
P33	status divergente, 10000 commit	5
P34	update -c con unione, 10000 commit	17
P35	status allineato, 10000 commit, commit-graph	4
P36	status da applicare, 10000 commit, commit-graph	5
P37	status divergente, 10000 commit, commit-graph	5
P38	update -c con unione, 10000 commit, commit-graph	17
P41	status, file con creatore (senza rete)	8
P42	push di una versione al creatore	18
P43	pull -c di una versione dal creatore	25
P44	status --remote	12
P45	link -c remoto dal creatore	34
EOF
}

limiti | awk -F '\t' -v tutte="$tutte" '
NR == FNR {
	k = $1 "\t" $2
	lim[k] = $3; ordine[++n] = k
	next
}
/^RIS\t/ {
	k = $2 "\t" $3
	visto[k] = 1
	if (!(k in lim)) extra[++ne] = k
	proc[k] = $4; med[k] = $5; rc[k] = $9
}
function riga(k, l, esito,   a) {
	split(k, a, "\t")
	printf "| %s | %s | %s | %s | %s | %s |\n", a[1], a[2], proc[k], l, med[k], esito
}
END {
	print "| id | misura | processi | limite | mediana ms | esito |"
	print "|---|---|---:|---:|---:|---|"
	for (i = 1; i <= n; i++) {
		k = ordine[i]
		if (!(k in visto)) {
			if (tutte) { split(k, a, "\t"); printf "| %s | %s | | %s | | **MANCA** |\n", a[1], a[2], lim[k]; err++ }
			continue
		}
		e = "ok"
		if (rc[k] != 0) { e = "**ERRORE** (codice " rc[k] ")"; err++ }
		else if (proc[k] > lim[k] + 0) { e = sprintf("**+%d PROCESSI**", proc[k] - lim[k]); err++ }
		else if (proc[k] < lim[k] + 0) e = sprintf("%d in meno: abbassare il limite", lim[k] - proc[k])
		riga(k, lim[k], e)
	}
	for (i = 1; i <= ne; i++) {
		k = extra[i]
		e = "senza limite"
		if (rc[k] != 0) { e = "**ERRORE** (codice " rc[k] ")"; err++ }
		riga(k, "-", e)
	}
	print ""
	if (err) printf "%d misure non passano.\n", err
	else print "Tutte le misure entro i limiti."
	exit err > 0
}' - "$grezzo"
