# blametrace - build, tests and sanitizer runs.
#
#   make            build build/blametrace
#   make check      unit + integration tests
#   make asan       rebuild in build/asan with ASan+UBSan and run make check
#   make valgrind   run make check with blametrace under valgrind
#   make bench      tracing overhead: untraced, --no-seccomp, seccomp
#   make gui        build build/blametrace-gui (needs GTK 4 and libadwaita)
#   make check-gui  drive the real window (needs a display, or xvfb-run)
#   make clean

CC         ?= gcc
PKG_CONFIG ?= pkg-config
BUILD      ?= build
SAN_FLAGS  ?=
RUNNER     ?=

DW_CFLAGS := $(shell $(PKG_CONFIG) --cflags libdw 2>/dev/null)
DW_LIBS   := $(shell $(PKG_CONFIG) --libs libdw 2>/dev/null || echo -ldw -lelf)

WARN     := -Wall -Wextra -Werror
CFLAGS   ?= -g
BTCFLAGS := -std=c11 $(WARN) $(CFLAGS) -D_GNU_SOURCE -Iinclude $(DW_CFLAGS) $(SAN_FLAGS) -MMD -MP
LDFLAGS  ?=
BTLDFLAGS := $(LDFLAGS) $(SAN_FLAGS)

SRCS      := $(wildcard src/*.c)
LIB_SRCS  := $(filter-out src/main.c,$(SRCS))
OBJS      := $(SRCS:src/%.c=$(BUILD)/obj/%.o)
LIB_OBJS  := $(LIB_SRCS:src/%.c=$(BUILD)/obj/%.o)
# The part of the GUI that does not need GTK: built and tested by make check.
CORE_SRCS := $(wildcard gui/core/*.c)
CORE_OBJS := $(CORE_SRCS:gui/core/%.c=$(BUILD)/gui-core/%.o)
UNIT_SRCS := $(wildcard tests/unit/*.c)
UNIT_OBJS := $(UNIT_SRCS:tests/unit/%.c=$(BUILD)/unit/%.o)

BIN      := $(BUILD)/blametrace
UNIT_BIN := $(BUILD)/test_unit
SINK_BIN := $(BUILD)/tcp_sink
JQ_BIN   := $(BUILD)/jsonl_query
URING_BIN := $(BUILD)/uring
BENCH_BIN := $(BUILD)/bench_syscalls

# The GUI. pkg-config is asked about GTK only when one of its targets is
# built: the rest of this file does not need it.
GUI_PKGS   := libadwaita-1 gtk4 gio-unix-2.0
GUI_CFLAGS  = $(shell $(PKG_CONFIG) --cflags $(GUI_PKGS)) -Igui/core -Igui/ui -I$(BUILD)/gui-ui \
  -DGDK_VERSION_MIN_REQUIRED=GDK_VERSION_4_10 -DADW_VERSION_MIN_REQUIRED=ADW_VERSION_1_4
GUI_LIBS    = $(shell $(PKG_CONFIG) --libs $(GUI_PKGS))
GUI_SRCS   := $(wildcard gui/ui/*.c)
GUI_OBJS   := $(GUI_SRCS:gui/ui/%.c=$(BUILD)/gui-ui/%.o)
# What the GUI shares with blametrace: no ptrace, no libdw.
SHARED     := common json strmap normalize behaviour trace
SHARED_LIB := $(BUILD)/libblametrace.a
GUI_BIN    := $(BUILD)/blametrace-gui
GUI_TEST   := $(BUILD)/test_gui

.PHONY: all check unit integration asan valgrind bench gui gui-deps check-gui clean

all: $(BIN)

$(BIN): $(OBJS)
	$(CC) $(BTLDFLAGS) -o $@ $^ $(DW_LIBS)

$(BUILD)/obj/%.o: src/%.c | $(BUILD)/obj
	$(CC) $(BTCFLAGS) -c -o $@ $<

$(BUILD)/gui-core/%.o: gui/core/%.c | $(BUILD)/gui-core
	$(CC) $(BTCFLAGS) -Igui/core -c -o $@ $<

$(BUILD)/unit/%.o: tests/unit/%.c | $(BUILD)/unit
	$(CC) $(BTCFLAGS) -Itests/unit -Igui/core -c -o $@ $<

$(UNIT_BIN): $(UNIT_OBJS) $(CORE_OBJS) $(LIB_OBJS)
	$(CC) $(BTLDFLAGS) -o $@ $^ $(DW_LIBS)

# Test helper: not part of blametrace, never sanitized.
$(SINK_BIN): tests/helpers/tcp_sink.c | $(BUILD)
	$(CC) -std=c11 $(WARN) -g -D_GNU_SOURCE -o $@ $<

# Test program: calls io_uring_setup (no liburing needed).
$(URING_BIN): tests/helpers/uring.c | $(BUILD)
	$(CC) -std=c11 $(WARN) -g -D_GNU_SOURCE -pthread -o $@ $<

# Benchmark workload (make bench).
$(BENCH_BIN): tests/bench/syscalls.c | $(BUILD)
	$(CC) -std=c11 $(WARN) -g -O2 -D_GNU_SOURCE -o $@ $<

# Test helper: validates JSON Lines with blametrace's own parser.
$(JQ_BIN): tests/helpers/jsonl_query.c $(BUILD)/obj/json.o $(BUILD)/obj/common.o
	$(CC) $(BTCFLAGS) $(BTLDFLAGS) -o $@ $^

gui: $(GUI_BIN) $(BIN)

gui-deps:
	@$(PKG_CONFIG) --exists --print-errors "libadwaita-1 >= 1.4" "gtk4 >= 4.10" gio-unix-2.0

$(BUILD)/gui-ui/%.o: gui/ui/%.c | $(BUILD)/gui-ui gui-deps
	$(CC) $(BTCFLAGS) $(GUI_CFLAGS) -c -o $@ $<

# The style sheet as a C string.
$(BUILD)/gui-ui/style.inc: gui/ui/style.css | $(BUILD)/gui-ui
	sed 's/[\\"]/\\&/g; s/.*/"&\\n"/' $< > $@.tmp && mv $@.tmp $@

$(BUILD)/gui-ui/window.o: $(BUILD)/gui-ui/style.inc

$(SHARED_LIB): $(SHARED:%=$(BUILD)/obj/%.o) $(CORE_OBJS)
	rm -f $@
	$(AR) rcs $@ $^

$(GUI_BIN): $(GUI_OBJS) $(SHARED_LIB)
	$(CC) $(BTLDFLAGS) -o $@ $^ $(GUI_LIBS)

$(GUI_TEST): $(BUILD)/gui-ui/test_gui.o $(filter-out %/main.o,$(GUI_OBJS)) $(SHARED_LIB)
	$(CC) $(BTLDFLAGS) -o $@ $^ $(GUI_LIBS)

$(BUILD)/gui-ui/test_gui.o: tests/gui/test_gui.c | $(BUILD)/gui-ui gui-deps
	$(CC) $(BTCFLAGS) $(GUI_CFLAGS) -c -o $@ $<

check-gui: $(GUI_TEST) $(GUI_BIN) $(BIN) $(SINK_BIN) $(URING_BIN)
	BT_BIN="$(abspath $(BIN))" BT_GUI="$(abspath $(GUI_BIN))" BT_GUI_TEST="$(abspath $(GUI_TEST))" \
	BT_TCP_SINK="$(abspath $(SINK_BIN))" BT_URING="$(abspath $(URING_BIN))" sh tests/gui/run.sh

$(BUILD) $(BUILD)/obj $(BUILD)/unit $(BUILD)/gui-core $(BUILD)/gui-ui:
	mkdir -p $@

check: unit integration

unit: $(UNIT_BIN)
	$(RUNNER) ./$(UNIT_BIN)

integration: $(BIN) $(SINK_BIN) $(JQ_BIN) $(URING_BIN)
	BT_BIN="$(abspath $(BIN))" BT_TCP_SINK="$(abspath $(SINK_BIN))" BT_RUNNER="$(RUNNER)" \
	BT_JQ="$(abspath $(JQ_BIN))" BT_URING="$(abspath $(URING_BIN))" \
	  sh tests/integration/run_all.sh

asan:
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=0:exitcode=99 \
	UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1:exitcode=99 \
	  $(MAKE) BUILD=build/asan \
	  SAN_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer" check

# On Arch, valgrind needs ld.so symbols from debuginfod; a non-login shell
# may not have DEBUGINFOD_URLS set.
valgrind:
	DEBUGINFOD_URLS="$${DEBUGINFOD_URLS:-$$(cat /etc/debuginfod/*.urls 2>/dev/null)}" \
	$(MAKE) RUNNER="valgrind -q --error-exitcode=99 --leak-check=full \
	  --show-leak-kinds=definite,indirect --errors-for-leak-kinds=definite,indirect \
	  --trace-children=no" check

bench: $(BIN) $(BENCH_BIN)
	BT_BIN="$(abspath $(BIN))" BT_BENCH="$(abspath $(BENCH_BIN))" bash tests/bench/run.sh

clean:
	rm -rf build

-include $(OBJS:.o=.d) $(UNIT_OBJS:.o=.d) $(CORE_OBJS:.o=.d) $(GUI_OBJS:.o=.d) $(BUILD)/gui-ui/test_gui.d
