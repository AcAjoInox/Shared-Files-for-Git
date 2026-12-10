#!/bin/sh
# run.sh - test di prestazioni di git shared.
#
#   TMPDIR=<cartella esclusa dall'antivirus, forma C:/...> sh test/prestazioni/run.sh [filtro]
#
#   filtro       solo i p*.sh il cui nome lo contiene, glob (es. "gruppo", "p0[34]")
#   N=15         corse per misura (default 7; si prende la mediana)
#   MOLTI=50     file shared di P04 (default 20)
#   GRUPPO=32    peer di p02 (default 32, il limite)
#   STORIA=100000  commit della storia lunga di p03 (default 10000)
#
# Uno alla volta, mai in parallelo, a macchina scarica: i tempi dipendono
# dal carico, i processi no. Ogni giro va in risultati/<data>.txt; i
# migliori valori raggiunti stanno in migliori.tsv e si aggiornano da soli.
# Il confronto segnala: processi in piu' del migliore (regressione certa),
# tempo oltre +25% e +20 ms del migliore (da riverificare), soglia superata.

cd "$(dirname "$0")" || exit 1
command -v bash >/dev/null || { echo "serve bash (Git Bash)"; exit 1; }
[ -n "$TMPDIR" ] ||
	echo "# ATTENZIONE: TMPDIR non impostato, le repo vanno in /tmp: l'antivirus puo' falsare i tempi"

mkdir -p risultati
quando=$(date +%Y-%m-%d_%H%M)
out="risultati/$quando.txt"
codice=$(git -C ../.. rev-parse --short HEAD)
git -C ../.. diff --quiet HEAD -- src utils 2>/dev/null || codice="$codice+modifiche"

{
	echo "# $(date '+%Y-%m-%d %H:%M'), codice $codice, $(git --version), $(uname -s)"
	echo "# N=${N:-7} MOLTI=${MOLTI:-20} GRUPPO=${GRUPPO:-32} STORIA=${STORIA:-10000}"
} | tee "$out"

inizio=$(date +%s)
: >"$out.grezzo"
# Tracce trace2 della corsa non cronometrata di ogni misura: scomponi.sh
PREST_TRACCE="$(pwd -W 2>/dev/null || pwd)/risultati/$quando-tracce"
mkdir -p "$PREST_TRACCE"
export PREST_TRACCE
for p in p[0-9]*.sh; do
	# shellcheck disable=SC2254 # il filtro e' un glob: p0[23], gruppo
	case "$p" in *$1*) ;; *) continue ;; esac
	echo "# --- $p" | tee -a "$out"
	bash "$p" 2>&1 | tee -a "$out.grezzo" | grep -Ev '^(RIS|INFO)	' | tee -a "$out"
done
echo "# $(($(date +%s) - inizio)) s" | tee -a "$out"

# Confronto con i migliori. migliori.tsv: id, nome, processi, quando,
# mediana ms, quando. La chiave e' id + nome: il nome dice le dimensioni
# (es. "10000 commit"), che cambiano con STORIA, GRUPPO, MOLTI.
[ -f migliori.tsv ] || : >migliori.tsv
grep '^RIS	' "$out.grezzo" | awk -F '\t' -v quando="$quando" -v codice="$codice" '
FILENAME == "migliori.tsv" {
	k = $1 "\t" $2
	bp[k] = $3; bpd[k] = $4; bm[k] = $5; bmd[k] = $6; ordine[++n] = k; noto[k] = 1
	next
}
{
	k = $2 "\t" $3; p = $4 + 0; m = $5 + 0; s = $8; rc = $9
	nota = ""
	if (rc != 0) nota = nota " ERRORE"
	if (s != "-" && m > s + 0) nota = nota " SOPRA SOGLIA"
	if (!(k in noto)) { ordine[++n] = k; noto[k] = 1; nota = nota " nuova" }
	else {
		if (p > bp[k]) nota = nota sprintf(" +%d PROCESSI (migliore %d)", p - bp[k], bp[k])
		else if (p < bp[k]) nota = nota sprintf(" -%d processi", bp[k] - p)
		if (m > bm[k] * 1.25 && m > bm[k] + 20) nota = nota sprintf(" piu lento (migliore %d ms)", bm[k])
		else if (m < bm[k]) nota = nota " migliore tempo"
	}
	if (rc == 0) {
		if (!(k in bp) || p < bp[k]) { bp[k] = p; bpd[k] = quando " " codice }
		if (!(k in bm) || m < bm[k]) { bm[k] = m; bmd[k] = quando " " codice }
	}
	printf "  %-4s %-48s %4d proc %6d ms%s\n", $2, $3, p, m, nota > "/dev/stderr"
}
END {
	for (i = 1; i <= n; i++) {
		k = ordine[i]
		if (k in bp) printf "%s\t%d\t%s\t%d\t%s\n", k, bp[k], bpd[k], bm[k], bmd[k]
	}
}' migliori.tsv - 2>"$out.confronto" >migliori.nuovo && mv migliori.nuovo migliori.tsv

{
	echo "# --- confronto con i migliori (migliori.tsv)"
	cat "$out.confronto"
} | tee -a "$out"
rm -f "$out.confronto"
grep -Eq 'ERRORE|PROCESSI|SOPRA SOGLIA' "$out" && exit 1
exit 0
