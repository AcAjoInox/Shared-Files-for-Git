#!/bin/sh
# scomponi.sh - per ogni misura, i processi git che il comando avvia,
# raggruppati per comando git (dalle tracce trace2 salvate da run.sh).
#
#   sh test/prestazioni/scomponi.sh [<cartella tracce>] [<id>...]
#
# Senza cartella usa le tracce dell'ultimo giro. Per config e rev-parse il
# comando si scrive con la prima opzione (config -z, rev-parse
# --show-toplevel...): distingue le letture dell'avvio dal lavoro vero.

cd "$(dirname "$0")" || exit 1
if [ -d "$1" ]; then
	dir=$1
	shift
else
	dir=$(ls -d risultati/*-tracce 2>/dev/null | tail -n 1)
fi
[ -d "$dir" ] || { echo "nessuna traccia: lanciare run.sh"; exit 1; }
echo "# tracce: $dir"

for f in "$dir"/P*.json; do
	id=$(basename "$f" .json)
	if [ $# -gt 0 ]; then
		case " $* " in *" $id "*) ;; *) continue ;; esac
	fi
	awk -v id="$id" '
	/"event":"start"/ {
		s = $0
		i = index(s, "\"argv\":[")
		s = substr(s, i + 8)
		s = substr(s, 1, index(s, "]") - 1)
		sub(/^"/, "", s); sub(/"$/, "", s)
		n = split(s, a, "\",\"")
		if (++visti == 1) { primo = s; next }	# il comando misurato
		k = 2
		while (k <= n) {
			if (a[k] == "-C" || a[k] == "-c") k += 2
			else if (a[k] ~ /^--(git-dir|work-tree|literal-pathspecs|no-pager|no-replace-objects|no-optional-locks)/) k++
			else break
		}
		cmd = a[k]
		if (cmd ~ /[\/\\:]/) cmd = "(path)"
		if ((cmd == "config" || cmd == "rev-parse") && k < n && a[k + 1] ~ /^-/) cmd = cmd " " a[k + 1]
		conta[cmd]++
		tot++
	}
	END {
		printf "%s  %d processi\n", id, tot
		for (c in conta) printf "%6d  %s\n", conta[c], c | "sort -rn"
		close("sort -rn")
	}' "$f"
done
