# git shared - build
#
#   make            compila build/git-shared (build/git-shared.exe su Windows)
#                   e build/git-shared-maps, il programma a parte di
#                   "git shared maps" (D-123), build/git-shared-live,
#                   quello di "git shared live" (D-149),
#                   build/git-shared-group, quello di "git shared group"
#                   (D-158), e build/git-shared-twin, quello di
#                   "git shared twin", se c'e' twin/ (in sviluppo)
#   make test       compila ed esegue i test in test/ (serve sh: Git Bash),
#                   JOBS alla volta: di default meta' dei processori,
#                   make test JOBS=1 per uno alla volta
#                   make test T="t0009 0024" solo quei file (sviluppo);
#                   quando gira la suite completa: test/run.sh
#   make test-uso   test d'uso in test/uso/: l'utente che usa i comandi e
#                   legge status (GS_GITHUB_BASE=... anche su GitHub)
#   make doc        pagina HTML e man page di "git shared --help"
#   make install    copia gli eseguibili in $(PREFIX) e installa la pagina di
#                   "git shared --help" (HTML in git --html-path su Windows,
#                   man in ~/.local/share/man/man1 su Linux)
#   make clean      cancella build/
#   make win-release
#                   eseguibili Windows in dist/windows/ (git-shared.exe e
#                   gli strati), compilati dai sorgenti
#                   dell'ultimo tag (TAG=<tag> per
#                   un altro), senza simboli, solo DLL di sistema, provato
#                   prima di copiarlo. Solo su Windows, da Git Bash
#
# Le pagine di aiuto sono in help/, una per comando: tools/embed.c le
# incorpora nell'eseguibile e ne ricava HTML e man (D-087).
#
# Strati sopra il core (D-124): maps/ e' git-shared-maps, un eseguibile a
# parte che usa utils/ e non src/; "git shared maps" lo lancia dal PATH.
# live/ e' git-shared-live, con la visita del gruppo di maps (maps/group.c).
# group/ e' git-shared-group, con la lettura della porcelain di maps.
# twin/ e' git-shared-twin: un guscio in C con dentro il motore in Python
# (twin/engine.py), che serve solo a chi lo lancia e non per compilare.
# Per ora e' in sviluppo e non versionato (.gitignore): si compila solo se
# la cartella c'e'.
#
# PREFIX di default: ~/bin su Linux, %USERPROFILE%\bin su Windows.
# Su Windows serve MinGW-w64 GCC. make funziona da Git Bash, PowerShell e cmd.

CC       := gcc
CFLAGS   := -std=c11 -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes \
            -O2 -g
# src/: il core. utils/: moduli di base, senza dipendenze da src/ (§6.2).
SRC_DIRS := src utils
BUILD    := build
CPPFLAGS += $(addprefix -I,$(SRC_DIRS))

ifeq ($(OS),Windows_NT)
EXE      := .exe
PLAT     := win
# printf conforme a C99 (%zu, ...) invece di quello di msvcrt
CPPFLAGS += -D__USE_MINGW_ANSI_STDIO=1
LDLIBS   += -lshell32 -lbcrypt
# HOME esiste solo in Git Bash; USERPROFILE sempre. Barre in avanti:
# vanno bene sia per sh sia, dopo la conversione di winpath, per cmd.
PREFIX   ?= $(subst \,/,$(USERPROFILE))/bin
# MinGW make esegue le ricette con sh se lo trova nel PATH (Git Bash),
# altrimenti con cmd.exe (PowerShell, cmd), anche se $(SHELL) dice sh.exe.
# In cmd "echo $0" stampa "$0" cosi' com'e': e' il modo per riconoscerlo.
ifeq ($(shell echo $$0),$$0)
CMD_SHELL := 1
endif
else
EXE      :=
PLAT     := posix
PREFIX   ?= $(HOME)/bin
endif

# Comandi di file system per la shell in uso.
winpath = $(subst /,\,$1)
ifdef CMD_SHELL
MKDIR = if not exist "$(call winpath,$1)" mkdir "$(call winpath,$1)"
CP    = copy /Y "$(call winpath,$1)" "$(call winpath,$2)" >NUL
RMDIR = if exist "$(call winpath,$1)" rmdir /S /Q "$(call winpath,$1)"
RUN   = $(call winpath,$1)
# Copia che non ferma make: $3 e' il messaggio se non riesce.
TRYCP = copy /Y "$(call winpath,$1)" "$(call winpath,$2)" >NUL 2>&1 || echo $3
else
MKDIR = mkdir -p "$1"
CP    = cp "$1" "$2"
RMDIR = rm -rf "$1"
RUN   = $1
TRYCP = cp "$1" "$2" 2>/dev/null || echo "$3"
endif

# Codice per piattaforma: i file *_win.c e *_posix.c (§6.2).
ALL_C    := $(foreach d,$(SRC_DIRS),$(wildcard $(d)/*.c))
SRC      := $(filter-out %_win.c %_posix.c,$(ALL_C)) \
            $(filter %_$(PLAT).c,$(ALL_C))
# Oggetti tutti in build/: i nomi dei file sono unici tra le cartelle.
OBJ      := $(addprefix $(BUILD)/,$(notdir $(SRC:.c=.o)))
BIN      := $(BUILD)/git-shared$(EXE)
vpath %.c $(SRC_DIRS)

# git-shared-maps (D-123): maps/*.c con i moduli di utils/, oggetti in
# build/maps/; la sua pagina di aiuto e' solo sua.
UTIL_OBJ := $(filter $(addprefix $(BUILD)/,$(notdir $(patsubst %.c,%.o,$(filter utils/%,$(SRC))))),$(OBJ))
MAPS_DIR := $(BUILD)/maps
MAPS_TXT := help/maps.txt help/it/maps.txt
MAPS_HELP_C := $(MAPS_DIR)/help_text.c
MAPS_OBJ := $(addprefix $(MAPS_DIR)/,$(notdir $(patsubst %.c,%.o,$(wildcard maps/*.c)))) \
            $(MAPS_DIR)/help_text.o
MAPS_BIN := $(BUILD)/git-shared-maps$(EXE)
MAPS_CPPFLAGS := -Imaps -Igroup -Iutils $(filter -D%,$(CPPFLAGS))
# La sezione GROUPS legge i file del gruppo con il parser di group/ (D-167).
MAPS_GROUP_OBJ := $(BUILD)/group/gfile.o

# git-shared-live (D-149): live/*.c, la visita del gruppo e la lettura
# della porcelain di maps/, i moduli di utils/; oggetti in build/live/.
LIVE_DIR := $(BUILD)/live
LIVE_TXT := help/live.txt help/it/live.txt
LIVE_HELP_C := $(LIVE_DIR)/help_text.c
# Socket per piattaforma (net_win.c, net_posix.c), come in src/ e utils/;
# la pagina (live/page.html) incorporata da tools/embed.c. Winsock solo
# per live: il core non usa la rete.
LIVE_ALL_C := $(wildcard live/*.c)
LIVE_C   := $(filter-out %_win.c %_posix.c,$(LIVE_ALL_C)) $(filter %_$(PLAT).c,$(LIVE_ALL_C))
LIVE_PAGE_C := $(LIVE_DIR)/page.c
LIVE_OBJ := $(addprefix $(LIVE_DIR)/,$(notdir $(patsubst %.c,%.o,$(LIVE_C)))) \
            $(LIVE_DIR)/help_text.o $(LIVE_DIR)/page.o
LIVE_MAPS_OBJ := $(MAPS_DIR)/group.o $(MAPS_DIR)/porc.o $(MAPS_DIR)/vec.o
LIVE_BIN := $(BUILD)/git-shared-live$(EXE)
LIVE_CPPFLAGS := -Ilive -Imaps -Iutils $(filter -D%,$(CPPFLAGS))
ifeq ($(OS),Windows_NT)
LIVE_LDLIBS := -lws2_32
endif

# git-shared-group (D-158): group/*.c, la lettura della porcelain di maps/
# e i moduli di utils/; oggetti in build/group/.
GROUP_DIR := $(BUILD)/group
GROUP_TXT := help/group.txt help/it/group.txt
GROUP_HELP_C := $(GROUP_DIR)/help_text.c
GROUP_OBJ := $(addprefix $(GROUP_DIR)/,$(notdir $(patsubst %.c,%.o,$(wildcard group/*.c)))) \
            $(GROUP_DIR)/help_text.o
GROUP_BIN := $(BUILD)/git-shared-group$(EXE)
GROUP_CPPFLAGS := -Igroup -Imaps -Iutils $(filter -D%,$(CPPFLAGS))

# git-shared-twin: twin/twin.c con i moduli di utils/; il motore
# (twin/engine.py) incorporato da tools/embed.c, come la pagina di live.
TWIN_DIR := $(BUILD)/twin
TWIN_TXT := help/twin.txt help/it/twin.txt
TWIN_HELP_C := $(TWIN_DIR)/help_text.c
TWIN_ENGINE_C := $(TWIN_DIR)/engine.c
TWIN_OBJ := $(TWIN_DIR)/twin.o $(TWIN_DIR)/help_text.o $(TWIN_DIR)/engine.o
TWIN_ON  := $(wildcard twin/twin.c)
TWIN_BIN := $(if $(TWIN_ON),$(BUILD)/git-shared-twin$(EXE))
TWIN_CPPFLAGS := -Itwin -Iutils $(filter -D%,$(CPPFLAGS))

# Pagine di aiuto (D-087): help/*.txt -> build/help_text.c, generato.
# Quelle degli strati restano fuori dal core.
HELP_TXT := $(filter-out $(MAPS_TXT) $(LIVE_TXT) $(GROUP_TXT) $(TWIN_TXT),$(sort $(wildcard help/*.txt)) $(sort $(wildcard help/it/*.txt)))
EMBED    := $(BUILD)/embed$(EXE)
HELP_C   := $(BUILD)/help_text.c
OBJ      += $(BUILD)/help_text.o
# Pagina di "git shared --help" nella lingua scelta (shared.lang) quando si
# lancia make: rilanciare make install dopo "git shared lang" (D-088).
DOC_LANG := $(if $(filter it,$(shell git config --get shared.lang)),it,en)
DOC_SRC  := $(if $(filter it,$(DOC_LANG)),help/it/git-shared.txt,help/git-shared.txt)
DOC_HTML := $(BUILD)/doc-$(DOC_LANG)/git-shared.html
DOC_MAN  := $(BUILD)/doc-$(DOC_LANG)/git-shared.1
# Pagina di "git shared-maps --help", che git apre come per git-shared.
DOC_MAPS_SRC  := $(if $(filter it,$(DOC_LANG)),help/it/maps.txt,help/maps.txt)
DOC_MAPS_HTML := $(BUILD)/doc-$(DOC_LANG)/git-shared-maps.html
DOC_MAPS_MAN  := $(BUILD)/doc-$(DOC_LANG)/git-shared-maps.1
DOC_LIVE_SRC  := $(if $(filter it,$(DOC_LANG)),help/it/live.txt,help/live.txt)
DOC_LIVE_HTML := $(BUILD)/doc-$(DOC_LANG)/git-shared-live.html
DOC_LIVE_MAN  := $(BUILD)/doc-$(DOC_LANG)/git-shared-live.1
DOC_GROUP_SRC  := $(if $(filter it,$(DOC_LANG)),help/it/group.txt,help/group.txt)
DOC_GROUP_HTML := $(BUILD)/doc-$(DOC_LANG)/git-shared-group.html
DOC_GROUP_MAN  := $(BUILD)/doc-$(DOC_LANG)/git-shared-group.1
DOC_TWIN_SRC  := $(if $(filter it,$(DOC_LANG)),help/it/twin.txt,help/twin.txt)
DOC_TWIN_HTML := $(if $(TWIN_ON),$(BUILD)/doc-$(DOC_LANG)/git-shared-twin.html)
DOC_TWIN_MAN  := $(if $(TWIN_ON),$(BUILD)/doc-$(DOC_LANG)/git-shared-twin.1)
ifeq ($(OS),Windows_NT)
HTML_DIR := $(shell git --html-path)
else
MANDIR   ?= $(HOME)/.local/share/man/man1
endif

all: $(BIN) $(MAPS_BIN) $(LIVE_BIN) $(GROUP_BIN) $(TWIN_BIN)

$(BIN): $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(MAPS_BIN): $(MAPS_OBJ) $(MAPS_GROUP_OBJ) $(UTIL_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(MAPS_DIR)/%.o: maps/%.c | $(MAPS_DIR)
	$(CC) $(MAPS_CPPFLAGS) $(CFLAGS) -MMD -MP -c -o $@ $<

$(MAPS_DIR): | $(BUILD)
	$(call MKDIR,$@)

$(MAPS_HELP_C): $(MAPS_TXT) $(EMBED) | $(MAPS_DIR)
	$(call RUN,$(EMBED)) -c $@ $(MAPS_TXT)

$(MAPS_DIR)/help_text.o: $(MAPS_HELP_C)
	$(CC) $(MAPS_CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(LIVE_BIN): $(LIVE_OBJ) $(LIVE_MAPS_OBJ) $(UTIL_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS) $(LIVE_LDLIBS)

$(LIVE_DIR)/%.o: live/%.c | $(LIVE_DIR)
	$(CC) $(LIVE_CPPFLAGS) $(CFLAGS) -MMD -MP -c -o $@ $<

$(LIVE_DIR): | $(BUILD)
	$(call MKDIR,$@)

$(LIVE_HELP_C): $(LIVE_TXT) $(EMBED) | $(LIVE_DIR)
	$(call RUN,$(EMBED)) -c $@ $(LIVE_TXT)

$(LIVE_DIR)/help_text.o: $(LIVE_HELP_C)
	$(CC) $(LIVE_CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(LIVE_PAGE_C): live/page.html $(EMBED) | $(LIVE_DIR)
	$(call RUN,$(EMBED)) -page $@ live_page live/page.html

$(LIVE_DIR)/page.o: $(LIVE_PAGE_C)
	$(CC) $(LIVE_CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(GROUP_BIN): $(GROUP_OBJ) $(LIVE_MAPS_OBJ) $(UTIL_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(GROUP_DIR)/%.o: group/%.c | $(GROUP_DIR)
	$(CC) $(GROUP_CPPFLAGS) $(CFLAGS) -MMD -MP -c -o $@ $<

$(GROUP_DIR): | $(BUILD)
	$(call MKDIR,$@)

$(GROUP_HELP_C): $(GROUP_TXT) $(EMBED) | $(GROUP_DIR)
	$(call RUN,$(EMBED)) -c $@ $(GROUP_TXT)

$(GROUP_DIR)/help_text.o: $(GROUP_HELP_C)
	$(CC) $(GROUP_CPPFLAGS) $(CFLAGS) -c -o $@ $<

ifneq ($(TWIN_ON),)
$(TWIN_BIN): $(TWIN_OBJ) $(UTIL_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(TWIN_DIR)/twin.o: twin/twin.c | $(TWIN_DIR)
	$(CC) $(TWIN_CPPFLAGS) $(CFLAGS) -MMD -MP -c -o $@ $<

$(TWIN_DIR): | $(BUILD)
	$(call MKDIR,$@)

$(TWIN_HELP_C): $(TWIN_TXT) $(EMBED) | $(TWIN_DIR)
	$(call RUN,$(EMBED)) -c $@ $(TWIN_TXT)

$(TWIN_DIR)/help_text.o: $(TWIN_HELP_C)
	$(CC) $(TWIN_CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(TWIN_ENGINE_C): twin/engine.py $(EMBED) | $(TWIN_DIR)
	$(call RUN,$(EMBED)) -page $@ twin_engine twin/engine.py

$(TWIN_DIR)/engine.o: $(TWIN_ENGINE_C)
	$(CC) $(TWIN_CPPFLAGS) $(CFLAGS) -c -o $@ $<
endif

$(BUILD)/%.o: %.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c -o $@ $<

$(BUILD):
	$(call MKDIR,$@)

# Strumento di build: gira sulla macchina che compila.
$(EMBED): tools/embed.c | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $<

$(HELP_C): $(HELP_TXT) $(EMBED)
	$(call RUN,$(EMBED)) -c $@ $(HELP_TXT)

$(BUILD)/help_text.o: $(HELP_C)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

doc: $(DOC_HTML) $(DOC_MAN) $(DOC_MAPS_HTML) $(DOC_MAPS_MAN) $(DOC_LIVE_HTML) $(DOC_LIVE_MAN) \
     $(DOC_GROUP_HTML) $(DOC_GROUP_MAN) $(DOC_TWIN_HTML) $(DOC_TWIN_MAN)

$(BUILD)/doc-$(DOC_LANG):
	$(call MKDIR,$@)

$(DOC_HTML): $(DOC_SRC) $(EMBED) | $(BUILD)/doc-$(DOC_LANG)
	$(call RUN,$(EMBED)) -html $@ $<

$(DOC_MAN): $(DOC_SRC) $(EMBED) | $(BUILD)/doc-$(DOC_LANG)
	$(call RUN,$(EMBED)) -man $@ $<

$(DOC_MAPS_HTML): $(DOC_MAPS_SRC) $(EMBED) | $(BUILD)/doc-$(DOC_LANG)
	$(call RUN,$(EMBED)) -html $@ $<

$(DOC_MAPS_MAN): $(DOC_MAPS_SRC) $(EMBED) | $(BUILD)/doc-$(DOC_LANG)
	$(call RUN,$(EMBED)) -man $@ $<

$(DOC_LIVE_HTML): $(DOC_LIVE_SRC) $(EMBED) | $(BUILD)/doc-$(DOC_LANG)
	$(call RUN,$(EMBED)) -html $@ $<

$(DOC_LIVE_MAN): $(DOC_LIVE_SRC) $(EMBED) | $(BUILD)/doc-$(DOC_LANG)
	$(call RUN,$(EMBED)) -man $@ $<

$(DOC_GROUP_HTML): $(DOC_GROUP_SRC) $(EMBED) | $(BUILD)/doc-$(DOC_LANG)
	$(call RUN,$(EMBED)) -html $@ $<

$(DOC_GROUP_MAN): $(DOC_GROUP_SRC) $(EMBED) | $(BUILD)/doc-$(DOC_LANG)
	$(call RUN,$(EMBED)) -man $@ $<

ifneq ($(TWIN_ON),)
$(DOC_TWIN_HTML): $(DOC_TWIN_SRC) $(EMBED) | $(BUILD)/doc-$(DOC_LANG)
	$(call RUN,$(EMBED)) -html $@ $<

$(DOC_TWIN_MAN): $(DOC_TWIN_SRC) $(EMBED) | $(BUILD)/doc-$(DOC_LANG)
	$(call RUN,$(EMBED)) -man $@ $<
endif

-include $(OBJ:.o=.d)
-include $(MAPS_OBJ:.o=.d)
-include $(LIVE_OBJ:.o=.d)
-include $(GROUP_OBJ:.o=.d)
-include $(TWIN_OBJ:.o=.d)

test: $(BIN) $(MAPS_BIN) $(LIVE_BIN) $(GROUP_BIN) $(TWIN_BIN)
ifdef CMD_SHELL
	@echo make test richiede sh: lanciarlo da Git Bash
	@exit 1
else
	sh test/run.sh $(T)
endif

test-uso: $(BIN) $(MAPS_BIN) $(LIVE_BIN) $(GROUP_BIN) $(TWIN_BIN)
ifdef CMD_SHELL
	@echo make test-uso richiede sh: lanciarlo da Git Bash
	@exit 1
else
	sh test/uso/run.sh
endif

install: $(BIN) $(MAPS_BIN) $(LIVE_BIN) $(GROUP_BIN) $(TWIN_BIN) doc
	$(call MKDIR,$(PREFIX))
	$(call CP,$(BIN),$(PREFIX)/git-shared$(EXE))
	$(call CP,$(MAPS_BIN),$(PREFIX)/git-shared-maps$(EXE))
	$(call CP,$(LIVE_BIN),$(PREFIX)/git-shared-live$(EXE))
	$(call CP,$(GROUP_BIN),$(PREFIX)/git-shared-group$(EXE))
ifneq ($(TWIN_ON),)
	$(call CP,$(TWIN_BIN),$(PREFIX)/git-shared-twin$(EXE))
endif
	@echo installato in $(PREFIX)
ifeq ($(OS),Windows_NT)
	@$(call TRYCP,$(DOC_HTML),$(HTML_DIR)/git-shared.html,per git shared --help copiare $(DOC_HTML) in $(HTML_DIR) - servono i permessi di amministratore)
	@$(call TRYCP,$(DOC_MAPS_HTML),$(HTML_DIR)/git-shared-maps.html,per git shared-maps --help copiare $(DOC_MAPS_HTML) in $(HTML_DIR))
	@$(call TRYCP,$(DOC_LIVE_HTML),$(HTML_DIR)/git-shared-live.html,per git shared-live --help copiare $(DOC_LIVE_HTML) in $(HTML_DIR))
	@$(call TRYCP,$(DOC_GROUP_HTML),$(HTML_DIR)/git-shared-group.html,per git shared-group --help copiare $(DOC_GROUP_HTML) in $(HTML_DIR))
ifneq ($(TWIN_ON),)
	@$(call TRYCP,$(DOC_TWIN_HTML),$(HTML_DIR)/git-shared-twin.html,per git shared-twin --help copiare $(DOC_TWIN_HTML) in $(HTML_DIR))
endif
else
	$(call MKDIR,$(MANDIR))
	$(call CP,$(DOC_MAN),$(MANDIR)/git-shared.1)
	$(call CP,$(DOC_MAPS_MAN),$(MANDIR)/git-shared-maps.1)
	$(call CP,$(DOC_LIVE_MAN),$(MANDIR)/git-shared-live.1)
	$(call CP,$(DOC_GROUP_MAN),$(MANDIR)/git-shared-group.1)
ifneq ($(TWIN_ON),)
	$(call CP,$(DOC_TWIN_MAN),$(MANDIR)/git-shared-twin.1)
endif
endif

clean:
	$(call RMDIR,$(BUILD))

# Eseguibile per chi non compila (dist/windows): dai sorgenti del tag, non
# dal working tree, quindi uguale per chiunque lo rifaccia. git archive in
# build/win-release/<tag>, make li', strip; poi due controlli prima della
# copia: nessuna DLL fuori da System32 (libgcc, libwinpthread...) e
# "git-shared help" che risponde. Lo stesso per git-shared-maps.exe,
# git-shared-live.exe, git-shared-group.exe e git-shared-twin.exe, se il
# tag li ha (D-123, D-149, D-158). Dopo: aggiornare la
# versione nei README.
TAG ?=
DIST_EXE := dist/windows/git-shared.exe
DIST_MAPS := dist/windows/git-shared-maps.exe
DIST_LIVE := dist/windows/git-shared-live.exe
DIST_GROUP := dist/windows/git-shared-group.exe
DIST_TWIN := dist/windows/git-shared-twin.exe

win-release:
ifneq ($(OS),Windows_NT)
	@echo make win-release solo su Windows
	@exit 1
else ifdef CMD_SHELL
	@echo make win-release richiede sh: lanciarlo da Git Bash
	@exit 1
else
	@set -e; \
	tag="$(TAG)"; \
	if [ -z "$$tag" ]; then tag=$$(git describe --tags --abbrev=0); fi; \
	git rev-parse -q --verify "refs/tags/$$tag" >/dev/null || \
		{ echo "win-release: il tag $$tag non c'e'"; exit 1; }; \
	dir="$(BUILD)/win-release/$$tag"; \
	rm -rf "$$dir"; mkdir -p "$$dir"; \
	echo "win-release: sorgenti di $$tag in $$dir"; \
	git archive "$$tag" | tar -x -C "$$dir"; \
	$(MAKE) --no-print-directory -C "$$dir"; \
	exe="$$dir/build/git-shared.exe"; \
	maps="$$dir/build/git-shared-maps.exe"; \
	[ -f "$$maps" ] || maps=""; \
	live="$$dir/build/git-shared-live.exe"; \
	[ -f "$$live" ] || live=""; \
	group="$$dir/build/git-shared-group.exe"; \
	[ -f "$$group" ] || group=""; \
	twin="$$dir/build/git-shared-twin.exe"; \
	[ -f "$$twin" ] || twin=""; \
	sys=$$(cygpath -u "$$SYSTEMROOT")/System32; \
	for e in "$$exe" $$maps $$live $$group $$twin; do \
		strip "$$e"; \
		for dll in $$(objdump -p "$$e" | sed -n 's/^[[:space:]]*DLL Name: //p'); do \
			[ -f "$$sys/$$dll" ] || \
				{ echo "win-release: $$dll non e' una DLL di sistema"; exit 1; }; \
		done; \
	done; \
	"$$exe" help >/dev/null || \
		{ echo "win-release: $$exe help non risponde"; exit 1; }; \
	[ -z "$$maps" ] || "$$maps" -h >/dev/null || \
		{ echo "win-release: $$maps -h non risponde"; exit 1; }; \
	[ -z "$$live" ] || "$$live" -h >/dev/null || \
		{ echo "win-release: $$live -h non risponde"; exit 1; }; \
	[ -z "$$group" ] || "$$group" -h >/dev/null || \
		{ echo "win-release: $$group -h non risponde"; exit 1; }; \
	[ -z "$$twin" ] || "$$twin" -h >/dev/null || \
		{ echo "win-release: $$twin -h non risponde"; exit 1; }; \
	mkdir -p "$(dir $(DIST_EXE))"; \
	cp "$$exe" "$(DIST_EXE)"; \
	echo "win-release: $(DIST_EXE) da $$tag ($$(wc -c <"$(DIST_EXE)") byte)"; \
	if [ -n "$$maps" ]; then \
		cp "$$maps" "$(DIST_MAPS)"; \
		echo "win-release: $(DIST_MAPS) da $$tag ($$(wc -c <"$(DIST_MAPS)") byte)"; \
	fi; \
	if [ -n "$$live" ]; then \
		cp "$$live" "$(DIST_LIVE)"; \
		echo "win-release: $(DIST_LIVE) da $$tag ($$(wc -c <"$(DIST_LIVE)") byte)"; \
	fi; \
	if [ -n "$$group" ]; then \
		cp "$$group" "$(DIST_GROUP)"; \
		echo "win-release: $(DIST_GROUP) da $$tag ($$(wc -c <"$(DIST_GROUP)") byte)"; \
	fi; \
	if [ -n "$$twin" ]; then \
		cp "$$twin" "$(DIST_TWIN)"; \
		echo "win-release: $(DIST_TWIN) da $$tag ($$(wc -c <"$(DIST_TWIN)") byte)"; \
	fi
endif

.PHONY: all test test-uso doc install clean win-release
