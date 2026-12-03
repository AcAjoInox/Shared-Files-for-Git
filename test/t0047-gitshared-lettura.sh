#!/bin/sh
# t0047-gitshared-lettura.sh - .gitshared letto come lo legge git config
# (REQ-F-021).
#
# Lo stesso .gitshared scritto in forme diverse ma uguali per git config
# (commenti, CRLF, BOM, maiuscole, spazi, virgolette, continuazioni,
# sezioni divise, include, chiavi sconosciute, forma vecchia [shared.nome])
# deve dare lo stesso status --porcelain del file canonico; un file non
# valido lo stesso errore di git config. Scritto prima di leggere
# .gitshared in C: il riferimento e' git config.

. "$(dirname "$0")/lib.sh"

make_repo A
cd "$TRASH/A" || exit 1
put o.txt o
put f.h f
mkdir "dir con spazi"
put "dir con spazi/g #1.h" g
put h.h h
for p in f.h "dir con spazi/g #1.h" h.h; do
	git shared set -c -- "$p" >/dev/null
done

# I valori delle tre sezioni, dal file canonico
v() {
	git config -f "$TRASH/canonico" "shared.$1.$2"
}
cp .gitshared "$TRASH/canonico"
git shared status --porcelain >"$TRASH/atteso" 2>&1
I1=$(v f.h id)
I2=$(v "g #1.h" id)
I3=$(v h.h id)
Z=$(v f.h birth)
BA=$(v f.h base)

# forma <descrizione>: .gitshared (gia' scritto) committato, poi lo stesso
# status --porcelain del canonico; poi il canonico rimesso
forma() {
	# la forma deve essere davvero diversa: un sed che non trova la riga
	# lascerebbe il canonico, e il confronto passerebbe per niente
	expect_fail "$1: la forma e' diversa dal canonico" cmp -s .gitshared "$TRASH/canonico"
	git commit -q -m "forma: $1" -- .gitshared
	git shared status --porcelain >"$TRASH/ottenuto" 2>&1
	if cmp -s "$TRASH/ottenuto" "$TRASH/atteso"; then
		ok "$1: status come con il file canonico"
	else
		not_ok "$1: status come con il file canonico" \
			"ottenuto: $(tr '\n' '|' <"$TRASH/ottenuto")" \
			"atteso:   $(tr '\n' '|' <"$TRASH/atteso")"
	fi
	cp "$TRASH/canonico" .gitshared
	git commit -q -m "canonico" -- .gitshared
}

# non_valida <descrizione>: .gitshared (gia' scritto) non valido: lo stesso
# errore di git config, codice 128
non_valida() {
	expect_fail "$1: la forma e' diversa dal canonico" cmp -s .gitshared "$TRASH/canonico"
	git commit -q -m "non valida: $1" -- .gitshared
	run git shared status
	expect_rc "$1: codice 128" 128
	expect_err "$1: non si legge" "cannot read '.gitshared'"
	cp "$TRASH/canonico" .gitshared
	git commit -q -m "canonico" -- .gitshared
}

# Le tre sezioni nella forma di git, con un prefisso di indentazione e un
# separatore " = " dati
sezioni() {
	printf '[shared "f.h"]\n%sid%s%s\n%sbirth%s%s\n%spath%sf.h\n%sbranch%smain\n%sbase%s%s\n' \
		"$1" "$2" "$I1" "$1" "$2" "$Z" "$1" "$2" "$1" "$2" "$1" "$2" "$BA"
	printf '[shared "g #1.h"]\n%sid%s%s\n%sbirth%s%s\n%spath%s"dir con spazi/g #1.h"\n%sbranch%smain\n%sbase%s%s\n' \
		"$1" "$2" "$I2" "$1" "$2" "$Z" "$1" "$2" "$1" "$2" "$1" "$2" "$BA"
	printf '[shared "h.h"]\n%sid%s%s\n%sbirth%s%s\n%spath%sh.h\n%sbranch%smain\n%sbase%s%s\n' \
		"$1" "$2" "$I3" "$1" "$2" "$Z" "$1" "$2" "$1" "$2" "$1" "$2" "$BA"
}

# --- forme equivalenti -------------------------------------------------------------
sezioni '	' ' = ' >.gitshared
forma "ricostruito come git"

{
	printf '# un commento\n; un altro commento\n\n'
	printf '[shared "f.h"] ; commento dopo l intestazione\n'
	printf '\tid = %s # commento in fondo\n\tbirth = %s\n\tpath = f.h ; commento\n\tbranch = main\n\tbase = %s\n' "$I1" "$Z" "$BA"
	printf '\n# in mezzo\n'
	sezioni '	' ' = ' | sed -n '/g #1.h/,$p'
} >.gitshared
forma "commenti"

sed 's/$/\r/' "$TRASH/canonico" >.gitshared
git -c core.autocrlf=false add .gitshared
forma "CRLF"

{ printf '\357\273\277'; cat "$TRASH/canonico"; } >.gitshared
forma "BOM UTF-8 in testa"

sezioni '	' ' = ' | sed 's/^\[shared /[SHARED /; s/^\tid = /\tID = /; s/^\tpath = /\tPath = /; s/^\tbranch = /\tBRANCH = /' >.gitshared
forma "maiuscole in sezione e chiavi"

sezioni '' '=' >.gitshared
forma "niente indentazione, niente spazi"

{ sezioni '    ' '   =   ' | sed 's/^\[/\n\n[/'; } >.gitshared
forma "spazi in piu e righe vuote"

sezioni '	' ' = ' | sed 's/^\(\t\(id\|path\|branch\) = \)\(.*\)$/\1"\3"/; s/^\(\tpath = \)""\(.*\)""$/\1"\2"/' >.gitshared
forma "valori tra virgolette"

sezioni '	' ' = ' | sed 's|^\tpath = "dir con spazi/g #1.h"$|\tpath = dir" con spazi"/"g #1.h"|' >.gitshared
forma "virgolette a pezzi"

sezioni '	' ' = ' | sed 's|^\tpath = f.h$|\tpath = f\\\n.h|; s|^\tpath = "dir con spazi/g #1.h"$|\tpath = "dir con spazi/\\\ng #1.h"|' >.gitshared
forma "continuazioni"

{
	printf '[shared "f.h"]\n\tid = %s\n\tbirth = %s\n' "$I1" "$Z"
	sezioni '	' ' = ' | sed -n '/g #1.h/,$p'
	printf '[shared "f.h"]\n\tpath = f.h\n\tbranch = main\n\tbase = %s\n' "$BA"
} >.gitshared
forma "una sezione divisa in due"

printf '[shared "x.h"]\n\tid = 0123456789abcdef0123456789abcdef\n\tpath = x.h\n' >"$TRASH/A/altro.cfg"
{ printf '[include]\n\tpath = altro.cfg\n'; cat "$TRASH/canonico"; } >.gitshared
forma "include non seguito"

sezioni '	' ' = ' | sed 's/^\tbase = /\tnota = qualcosa\n\tflag\n\tbase = /' >.gitshared
forma "chiavi sconosciute, anche senza valore"

sezioni '	' ' = ' | sed 's/^\[shared "h.h"\]$/[shared.h.h]/' >.gitshared
forma "forma vecchia [shared.nome]"

# --- file non validi: lo stesso errore di git config --------------------------------
sezioni '	' ' = ' | sed 's/^\tpath = h.h$/\tpath = "h.h/' >.gitshared
non_valida "virgolette non chiuse"

sezioni '	' ' = ' | sed 's/^\[shared "h.h"\]$/[shared "h.h"/' >.gitshared
non_valida "intestazione senza parentesi"

sezioni '	' ' = ' | sed 's/^\tpath = h.h$/\tpa_th = h.h/' >.gitshared
non_valida "carattere non ammesso in una chiave"

sezioni '	' ' = ' | sed 's/^\tbranch = main$/\tquesto non va/' >.gitshared
non_valida "riga senza senso"

sezioni '	' ' = ' | sed 's/^\tbase = \(.*\)$/\tbase = \1 \\x/' >.gitshared
non_valida "escape sconosciuto"

done_testing
