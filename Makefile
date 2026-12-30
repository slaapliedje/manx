# unix-browser
#
#   make                  host build (Linux): tests, fuzzing, development
#   make TARGET=sysv4     static AMIX binary; runs on AMIX and, through
#                         atari-sysv-sp1's amx module, on Atari System V
#   make TARGET=irix      IRIX 6.5 (MIPS), built on the machine with SGUG
#                         RSE's gcc and gmake; or on Linux with IRIX_SYSROOT
#                         set (toolchain/irix-cc)
#   make TARGET=no64      host build as if the compiler had no 64-bit
#                         integer type (Helios C): `make TARGET=no64 test-no64`
#
# TARGET=sysv4 needs AMIX_SYSROOT (atari-sysv-sp1 amix/mksysroot.sh), the
# mint GCC and the SVR4 binutils of gcc-cross-amix (see toolchain/sysv4-cc).
# TARGET=irix on Linux needs IRIX_SYSROOT (an IRIX machine's /usr/include,
# /usr/lib32, and SGUG RSE's /usr/sgug/lib/gcc), clang, and the binutils of
# toolchain/build-irix-binutils.sh (see toolchain/irix-cc).

TARGET ?= host
B      := build/$(TARGET)

# the release (VERSION), and what the updater fetches for this build
# (net/update.h). PACKAGED=inst or tdnf: a package's copy, which the
# package system updates, never Manx itself.
VERSION := $(shell cat VERSION)
PACKAGED ?=

BEARSSL := third_party/bearssl

ifeq ($(TARGET),host)
CC      := cc
LD      := $(CC)
AR      := ar
OS      := os/host
CFLAGS  := -std=c99 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
BRFLAGS := -O2 -g
LDLIBS  :=
TERMLIB := -ltinfo
X11LIB  := -lX11
# xmanx's text in TrueType through Xft (frontend/x11/xtext.c) where the
# host has it; XFT=0 leaves it out (core fonts only)
XFT     ?= $(shell pkg-config --exists xft 2>/dev/null && echo 1 || echo 0)
ifeq ($(XFT),1)
CFLAGS  += -DMANX_XFT=1 $(shell pkg-config --cflags xft fontconfig xrender)
X11LIB  := $(shell pkg-config --libs xft fontconfig xrender) -lX11
endif
else ifeq ($(TARGET),sysv4)
AMIX_SYSROOT ?= $(HOME)/dev/asv/amix/sysroot
export AMIX_SYSROOT
ASV_CROSS ?= $(HOME)/opt/asv-cross
CC      := toolchain/sysv4-cc
LD      := toolchain/sysv4-ld
AR      := $(ASV_CROSS)/bin/m68k-cbm-sysv4-ar
OS      := os/sysv4
# -msoft-float: AMIX's libm returns doubles soft-float style, and nothing
# here needs the FPU
CPU     := -m68030 -msoft-float
OPT     ?= -O2
CFLAGS  := -DMANX_SYSV4 $(CPU) -std=gnu99 $(OPT) -fomit-frame-pointer -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
# BearSSL: no /dev/urandom, no 64-bit fast paths (the 68030 has none)
BROPT   ?= -O2
BRFLAGS := $(CPU) $(BROPT) -fomit-frame-pointer \
	-DBR_USE_URANDOM=0 -DBR_USE_UNIX_TIME=1 -DBR_64=0 -DBR_INT128=0 -DBR_UMUL128=0
LDLIBS  := -lsocket
TERMLIB := -ltermlib
X11LIB  := -lX11
else ifeq ($(TARGET),irix)
# IRIX 6.5 on MIPS, built natively with SGUG RSE's gcc 9 (n32); or, with
# IRIX_SYSROOT set, on Linux with toolchain/irix-cc (clang, and binutils
# from toolchain/build-irix-binutils.sh in IRIX_CROSS): then the programs
# need only IRIX's own libraries. Its own <stdint.h> (IRIX has only
# <inttypes.h>) and clock (no CLOCK_MONOTONIC); BearSSL's X25519 in place
# of crypt68k's 68030 code.
ifneq ($(IRIX_SYSROOT),)
export IRIX_SYSROOT
IRIX_CROSS ?= $(HOME)/opt/irix-cross
export IRIX_CROSS
CC      := toolchain/irix-cc
LD      := $(CC)
AR      := $(IRIX_CROSS)/bin/mips-sgi-irix6.5-ar
else
CC      := gcc
LD      := $(CC)
AR      := ar
endif
OS      := os/irix
IRIXINC := -Ios/irix/include
# (G= for a release: no debugging information. GNU strip can't be used
# instead: what it leaves of an IRIX program dies at once)
G       ?= -g
CFLAGS  := -DMANX_NO_C68K=1 $(IRIXINC) -std=gnu99 -O2 $(G) -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
BRFLAGS := $(IRIXINC) -O2 $(G) -DBR_USE_URANDOM=1 -DBR_USE_UNIX_TIME=1
LDLIBS  :=
ifneq ($(IRIX_SYSROOT),)
TERMLIB := -lcurses
X11LIB  := -lX11
else
TERMLIB := -ltinfo
X11LIB  := -L/usr/lib32 -lX11
endif
else ifeq ($(TARGET),win32)
# Windows 10 and 11 on x86-64, cross-built with mingw-w64 (tested under
# Wine): xmanx in a window of its own (frontend/win32), and ufetch
MINGW   ?= x86_64-w64-mingw32
CC      := $(MINGW)-gcc
LD      := $(CC)
AR      := $(MINGW)-ar
WINDRES := $(MINGW)-windres
OS      := os/win32
CFLAGS  := -DMANX_NO_C68K=1 -std=gnu99 -O2 $(G) -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
	-D_WIN32_WINNT=0x0A00 -DWIN32_LEAN_AND_MEAN
BRFLAGS := -O2 $(G)
LDLIBS  := -lws2_32 -liphlpapi -lcrypt32 -ladvapi32
TERMLIB :=
X11LIB  :=
else ifeq ($(TARGET),no64)
# the host, compiling as Helios C does for the transputer: no 64-bit
# integer type (tests/no_u64.h), so BearSSL's 32-bit code (BR_NO_U64)
CC      := cc
LD      := $(CC)
AR      := ar
OS      := os/host
# (os_time.c's _POSIX_C_SOURCE comes too late after the forced header)
NO64    := -include tests/no_u64.h
CFLAGS  := $(NO64) -D_POSIX_C_SOURCE=200112L -std=c99 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
BRFLAGS := $(NO64) -O2 -g
LDLIBS  :=
TERMLIB := -ltinfo
X11LIB  := -lX11
else ifeq ($(TARGET),tosx86)
# TOS/x86 (the SDK's compiler driver on the PATH; TOSCPU=x32 for the 64-bit
# system): ufetch and xmanx.app
TOSCPU  ?= i386
CC      := $(TOSCPU)-tos-gcc
LD      := $(CC)
AR      := llvm-ar
OS      := os/tosx86
CFLAGS  := -DMANX_TOS -DMANX_NO_C68K=1 -std=gnu99 -O2 $(G) -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-int-conversion
BRFLAGS := -O2 $(G)
LDLIBS  := -lm
TERMLIB :=
X11LIB  :=
else
$(error TARGET must be host, sysv4, irix, win32, tosx86 or no64)
endif

# the updater's name for the platform: AMIX's binary is Atari System V's
ifeq ($(TARGET),sysv4)
PLATFORM := sysv4-m68k
else ifeq ($(TARGET),irix)
PLATFORM := irix-mips
else ifeq ($(TARGET),win32)
PLATFORM := windows-x86_64
else
PLATFORM := $(shell uname -s | tr A-Z a-z)-$(shell uname -m)
endif

# SVG pictures (image/svg.c, third_party/nanosvg): floating point, so only
# where it is quick
ifneq ($(filter host win32 tosx86,$(TARGET)),)
CFLAGS += -DMANX_SVG -DMANX_BIG
LDLIBS += -lm
endif

# JavaScript (QuickJS-ng, third_party/quickjs-ng): so far $(B)/jsrun alone, which
# runs scripts without a page and measures them. Not on the retro machines.
ifneq ($(filter host win32 tosx86,$(TARGET)),)
JS ?= 1
endif
QJS := third_party/quickjs-ng
QJS_OBJ := $(patsubst %,$(B)/$(QJS)/%.o,quickjs libregexp libunicode dtoa)
QJSFLAGS := -std=gnu11 -O2 $(G) -w -D_GNU_SOURCE
ifeq ($(TARGET),tosx86)
# (no threads, as for DJGPP; -O3 for a K6 is 5-10% quicker there)
QJSFLAGS += -O3 -march=k6 -fomit-frame-pointer -D__DJGPP -include os/tosx86/tosmath.h
endif

JS_OBJ := $(B)/js/engine.o $(B)/js/page.o $(B)/js/dom_js.o $(QJS_OBJ)
ifeq ($(JS),1)
PAGEJS_OBJ := $(B)/src/pagejs.o $(JS_OBJ)
else
PAGEJS_OBJ := $(B)/src/pagejs_none.o
endif

CRYPT68K := third_party/crypt68k
INC := -Ios -Ijs -Inet -Itls -Itext -Ihtml -Istyle -Ilayout -Iimage -Ifont -Ifrontend -Isrc -Imail -Ibrowser -I$(BEARSSL)/inc \
	-I$(CRYPT68K)/include

OS_SRC := $(wildcard os/*.c) $(wildcard $(OS)/*.c)
OS_OBJ := $(OS_SRC:%.c=$(B)/%.o)

BR_SRC := $(wildcard $(BEARSSL)/src/*/*.c) $(BEARSSL)/src/settings.c
BR_OBJ := $(BR_SRC:%.c=$(B)/%.o)
BR_LIB := $(B)/libbearssl.a

NET_OBJ := $(patsubst %.c,$(B)/%.o,$(wildcard net/*.c))
# manxmail's: IMAP, SMTP, MIME, and the session over them (mail/manxmail.h)
MAIL_OBJ := $(patsubst %.c,$(B)/%.o,$(wildcard mail/*.c))
# crypt68k's X25519 (the key exchange), as a BearSSL br_ec_impl
C68K_OBJ := $(B)/$(CRYPT68K)/src/x25519.o $(B)/$(CRYPT68K)/src/fe_m68k.o \
	$(B)/$(CRYPT68K)/src/bearssl_x25519.o $(B)/$(CRYPT68K)/src/chapol_m68k.o
ifeq ($(TARGET),no64)
C68K_OBJ :=		# (68030 assembly: BearSSL's X25519 instead)
endif
ifeq ($(TARGET),irix)
C68K_OBJ :=		# (not a 68k: BearSSL's X25519 instead)
endif
ifneq ($(filter win32 tosx86,$(TARGET)),)
C68K_OBJ :=
endif
TLS_OBJ := $(patsubst %.c,$(B)/%.o,$(wildcard tls/*.c)) $(C68K_OBJ)
HTML_OBJ := $(patsubst %.c,$(B)/%.o,$(wildcard text/*.c html/*.c style/*.c layout/*.c))
IMG_OBJ := $(patsubst %.c,$(B)/%.o,$(wildcard image/*.c))
FONT_OBJ := $(patsubst %.c,$(B)/%.o,$(wildcard font/*.c))
# the browser library (browser/manx.h): the engine behind the programs
BROWSER_OBJ := $(patsubst %.c,$(B)/%.o,$(wildcard browser/*.c))

SPIKES := $(B)/tlsbench
TOOLS  := $(B)/manx $(B)/manxmail $(B)/libmanxmail.a $(B)/ufetch $(B)/manxtrust $(B)/uparse $(B)/t425wipe
FRONT_OBJ := $(patsubst %.c,$(B)/%.o,$(wildcard frontend/*.c))
# xmanx: the same browser in an X11 window (X11=0 to leave it out)
X11 ?= 1
X11_OBJ := $(patsubst %.c,$(B)/%.o,$(wildcard frontend/x11/*.c))
ifeq ($(X11),1)
TOOLS  += $(B)/xmanx $(B)/xmanxmail
endif
BENCH  := $(B)/bench_parse $(B)/bench_micro $(B)/bench_loops $(B)/bench_mem \
	$(B)/bench_inflate $(B)/bench_image $(B)/imgconv $(B)/xkeys $(B)/tp_check

ifeq ($(TARGET),win32)
# (no terminal programs: frontend/screen.c is terminfo's)
SPIKES :=
BENCH  :=
TOOLS  := $(B)/ufetch.exe $(B)/xmanx.exe
endif
ifeq ($(TARGET),tosx86)
SPIKES :=
BENCH  :=
TOOLS  := $(B)/ufetch $(B)/xmanx.app
endif

ifeq ($(JS),1)
TOOLS += $(B)/jsrun
endif

all: $(SPIKES) $(TOOLS) $(BENCH)

$(B)/tlsbench: $(B)/spikes/tlsbench.o $(B)/tls/rsavrfy.o $(B)/tls/ecvrfy.o $(B)/tls/sigmath.o $(B)/tls/mont.o $(B)/tls/sigpre.o $(B)/tls/tpoff.o $(B)/tls/tpwipe.o $(B)/tls/tpjob.o $(C68K_OBJ) $(OS_OBJ) $(BR_LIB)
	$(LD) -o $@ $^ $(LDLIBS)

# the ATW800/2's T425 against the 68030 (on the TT; elsewhere: "no device")
$(B)/tp_check: $(B)/tests/tp_check.o $(B)/tls/tpoff.o $(B)/tls/tpwipe.o $(B)/tls/tpjob.o $(B)/tls/sigmath.o $(B)/tls/mont.o $(OS_OBJ)
	$(LD) -o $@ $^ $(LDLIBS)

$(B)/manx: $(B)/src/manx.o $(BROWSER_OBJ) $(B)/src/pagecss.o $(B)/src/pagefont.o $(B)/src/pageframe.o $(FONT_OBJ) $(B)/src/pagejs_none.o $(B)/src/pageimg_none.o $(FRONT_OBJ) $(HTML_OBJ) $(NET_OBJ) $(TLS_OBJ) $(OS_OBJ) $(BR_LIB)
	$(LD) -o $@ $^ $(TERMLIB) $(LDLIBS)

$(B)/xmanx: $(B)/src/manx.o $(BROWSER_OBJ) $(B)/src/pagecss.o $(B)/src/pagefont.o $(B)/src/pageframe.o $(FONT_OBJ) $(PAGEJS_OBJ) $(B)/src/pageimg.o $(X11_OBJ) $(HTML_OBJ) $(IMG_OBJ) $(NET_OBJ) $(TLS_OBJ) $(OS_OBJ) $(BR_LIB)
	$(LD) -o $@ $^ $(X11LIB) $(LDLIBS)

# Windows: the same browser in a window of its own (frontend/win32), a
# GUI program (-mwindows: no console), with its resources (icon, version,
# the manifest for themed controls and high DPI)
WIN32_OBJ := $(patsubst %.c,$(B)/%.o,$(wildcard frontend/win32/*.c)) $(B)/frontend/win32/manx.res.o
$(B)/xmanx.exe: $(B)/src/manx.o $(BROWSER_OBJ) $(B)/src/pagecss.o $(B)/src/pagefont.o $(B)/src/pageframe.o $(FONT_OBJ) $(PAGEJS_OBJ) $(B)/src/pageimg.o $(WIN32_OBJ) $(HTML_OBJ) $(IMG_OBJ) $(NET_OBJ) $(TLS_OBJ) $(OS_OBJ) $(BR_LIB)
	$(LD) -mwindows -Wl,--stack,4194304 -o $@ $^ -lgdi32 -luser32 -lcomctl32 -luxtheme -lmsimg32 -lshell32 $(LDLIBS)

$(B)/ufetch.exe: $(B)/src/ufetch.o $(NET_OBJ) $(TLS_OBJ) $(OS_OBJ) $(BR_LIB)
	$(LD) -o $@ $^ $(LDLIBS)

# TOS/x86: the same browser in a GEM window (frontend/gem), its fonts in
# MANX\FONTS (stb_truetype draws them)
# (or the compiler makes floorf of floorf's own (float)floor(x))
$(B)/os/tosx86/fmath.o: CFLAGS += -fno-builtin
GEM_OBJ := $(patsubst %.c,$(B)/%.o,$(wildcard frontend/gem/*.c))
$(GEM_OBJ): CFLAGS += -Ithird_party/stb -Wno-pointer-sign
$(B)/xmanx.app: $(B)/src/manx.o $(BROWSER_OBJ) $(B)/src/pagecss.o $(B)/src/pagefont.o $(B)/src/pageframe.o $(FONT_OBJ) $(PAGEJS_OBJ) $(B)/src/pageimg.o $(GEM_OBJ) $(HTML_OBJ) $(IMG_OBJ) $(NET_OBJ) $(TLS_OBJ) $(OS_OBJ) $(BR_LIB)
	$(LD) --keep-elf -o $@ $^ -lgem $(LDLIBS)

comma := ,
$(B)/%.res.o: %.rc VERSION
	@mkdir -p $(dir $@)
	$(WINDRES) -I $(dir $<) -DMANX_VERSION_STR='\"$(VERSION)\"' \
		-DMANX_VERSION_RC=$(subst .,$(comma),$(VERSION)),0 $< $@

# mail: IMAP on a terminal, each message through the page engine
$(B)/manxmail: $(B)/src/manxmail.o $(FRONT_OBJ) $(HTML_OBJ) $(MAIL_OBJ) $(NET_OBJ) $(TLS_OBJ) $(OS_OBJ) $(BR_LIB)
	$(LD) -o $@ $^ $(TERMLIB) $(LDLIBS)

# xmanxmail: the same mail in an X11 window (the cells of frontend/x11, its
# buttons the program's own)
$(B)/xmanxmail: $(B)/src/manxmail.o $(X11_OBJ) $(HTML_OBJ) $(B)/image/pixels.o $(MAIL_OBJ) $(NET_OBJ) $(TLS_OBJ) $(OS_OBJ) $(BR_LIB)
	$(LD) -o $@ $^ $(X11LIB) $(LDLIBS)

# the mail library, for any front end: mail/manxmail.h, and this archive
# alone to link (the network, TLS and BearSSL are in it)
MAILLIB := $(B)/libmanxmail.a
$(MAILLIB): $(MAIL_OBJ) $(NET_OBJ) $(TLS_OBJ) $(OS_OBJ) $(B)/text/utf8.o $(B)/text/cstab.o $(BR_OBJ)
	rm -f $@
	$(AR) rcs $@ $^

# a front end with no screen, linked with the library alone (tests)
$(B)/mailcli: $(B)/tests/mailcli.o $(MAILLIB)
	$(LD) -o $@ $^ $(LDLIBS)

# a local port relayed to another machine's: mail tested on the TT against
# tests/mailserver.py on the development machine
$(B)/tcprelay: $(B)/tests/tcprelay.o $(OS_OBJ)
	$(LD) -o $@ $^ $(LDLIBS)

$(B)/$(QJS)/%.o: $(QJS)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(QJSFLAGS) -c $< -o $@

$(B)/js/engine.o $(B)/js/page.o $(B)/src/jsrun.o $(B)/src/pagejs.o: CFLAGS += -I$(QJS) -Ijs

# js/dom.js as a C string
$(B)/js/dom_js.c: js/dom.js Makefile
	@mkdir -p $(dir $@)
	{ echo 'const char js_dom_text[] ='; sed -e 's/\\/\\\\/g' -e 's/"/\\"/g' -e 's/^/"/' -e 's/$$/\\n"/' $<; echo ';'; } > $@

$(B)/js/dom_js.o: $(B)/js/dom_js.c
	$(CC) $(QJSFLAGS) -c $< -o $@


$(B)/jsrun: $(B)/src/jsrun.o $(B)/js/engine.o $(QJS_OBJ) $(OS_OBJ)
	$(LD) -o $@ $^ $(LDLIBS)

$(B)/ufetch: $(B)/src/ufetch.o $(NET_OBJ) $(TLS_OBJ) $(OS_OBJ) $(BR_LIB)
	$(LD) -o $@ $^ $(LDLIBS)

# zero the ATW800/2's T425's memory (the TT's boot runs it)
$(B)/t425wipe: $(B)/src/t425wipe.o $(B)/tls/tpwipe.o $(OS_OBJ)
	$(LD) -o $@ $^ $(LDLIBS)

$(B)/uparse: $(B)/src/uparse.o $(HTML_OBJ) $(NET_OBJ) $(TLS_OBJ) $(OS_OBJ) $(BR_LIB)
	$(LD) -o $@ $^ $(LDLIBS)

$(B)/bench_parse: $(B)/tests/bench_parse.o $(HTML_OBJ) $(B)/net/url.o $(OS_OBJ)
	$(LD) -o $@ $^ $(LDLIBS)

$(B)/bench_micro: $(B)/tests/bench_micro.o $(B)/html/tags.o $(OS_OBJ)
	$(LD) -o $@ $^ $(LDLIBS)

$(B)/bench_loops: $(B)/tests/bench_loops.o $(OS_OBJ)
	$(LD) -o $@ $^ $(LDLIBS)

$(B)/bench_inflate: $(B)/tests/bench_inflate.o $(B)/net/inflate.o $(OS_OBJ)
	$(LD) -o $@ $^ $(LDLIBS)

$(B)/bench_image: $(B)/tests/bench_image.o $(IMG_OBJ) $(B)/net/inflate.o $(OS_OBJ)
	$(LD) -o $@ $^ $(LDLIBS)

$(B)/imgconv: $(B)/tests/imgconv.o $(IMG_OBJ) $(B)/net/inflate.o $(OS_OBJ)
	$(LD) -o $@ $^ $(LDLIBS)

$(B)/xkeys: $(B)/tests/xkeys.o $(OS_OBJ)
	$(LD) -o $@ $^ $(X11LIB) $(LDLIBS)

$(B)/bench_mem: $(B)/tests/bench_mem.o $(OS_OBJ)
	$(LD) -o $@ $^ $(LDLIBS)

$(B)/manxtrust: $(B)/src/manxtrust.o $(NET_OBJ) $(TLS_OBJ) $(OS_OBJ) $(BR_LIB)
	$(LD) -o $@ $^ $(LDLIBS)

$(BR_LIB): $(BR_OBJ)
	rm -f $@
	$(AR) rcs $@ $^

$(B)/$(BEARSSL)/%.o: $(BEARSSL)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(BRFLAGS) -I$(BEARSSL)/inc -I$(BEARSSL)/src -c $< -o $@

$(B)/$(CRYPT68K)/%.o: $(CRYPT68K)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(CRYPT68K)/include -I$(CRYPT68K)/src -I$(BEARSSL)/inc -MMD -c $< -o $@

# The SVR4 assembler of 1997 dies on one of manx.c's switch jump tables
# ("Can't extend frag"); its switches are keys, so compare chains are
# no loss.
$(B)/src/manx.o $(B)/src/manxmail.o: CFLAGS += -fno-jump-tables

$(B)/net/update.o: VERSION
$(B)/net/update.o: CFLAGS += -DMANX_VERSION='"$(VERSION)"' \
	-DMANX_PLATFORM='"$(PLATFORM)"' -DMANX_PACKAGED='"$(PACKAGED)"'
# (also manx.o: its --version)
$(B)/src/manx.o: VERSION

$(B)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INC) -MMD -c $< -o $@

# host-only unit tests: each tests/test_NAME.c links with the modules
# (test_snprintf is special: it tests the SVR4 snprintf against glibc's)
# (test_no64 is TARGET=no64's: make TARGET=no64 test-no64)
TESTS := $(filter-out build/test/test_snprintf build/test/test_no64,\
	$(patsubst tests/%.c,build/test/%,$(wildcard tests/test_*.c)))

build/test/%: tests/%.c $(HTML_OBJ) $(IMG_OBJ) $(FONT_OBJ) $(NET_OBJ) $(MAIL_OBJ) $(TLS_OBJ) $(OS_OBJ) $(BR_LIB)
	@mkdir -p build/test
	$(CC) $(CFLAGS) $(INC) -o $@ $^ $(LDLIBS)

build/test/test_dom: tests/test_dom.c $(JS_OBJ) $(HTML_OBJ) $(IMG_OBJ) $(FONT_OBJ) $(NET_OBJ) $(TLS_OBJ) $(OS_OBJ) $(BR_LIB)
	@mkdir -p build/test
	$(CC) $(CFLAGS) $(INC) -Ijs $^ -o $@ $(LDLIBS)

# (TOS/x86's allocator: 32-bit, where this machine can)
build/test/test_alloc: tests/test_alloc.c os/tosx86/alloc.c
	@mkdir -p build/test
	$(CC) -m32 -O2 -o $@ $< 2> /dev/null || $(CC) -O2 -o $@ $<

build/test/test_snprintf: tests/test_snprintf.c os/sysv4/snprintf.c
	@mkdir -p build/test
	cc -std=c99 -Wall -Dvsnprintf=ub_vsnprintf -Dsnprintf=ub_snprintf \
		-c os/sysv4/snprintf.c -o build/test/snprintf.o
	cc -std=c99 -Wall -Wno-format -Wno-format-truncation \
		tests/test_snprintf.c build/test/snprintf.o -o $@

# test_inflate decodes gzip/zlib made by Python from corpus pages (and
# stored/empty streams) when the corpus is there
INFLATE_PAGES = $(wordlist 1,6,$(wildcard build/corpus/*.html))

test: $(TESTS) build/test/test_snprintf $(B)/tlsbench $(B)/mailcli $(B)/ufetch $(B)/jsrun $(B)/manxmail
	@for t in $(filter-out build/test/test_inflate build/test/test_image build/test/test_pss build/test/test_dom,$(TESTS)) build/test/test_snprintf; do $$t || exit 1; done
	build/test/test_inflate $$(python3 tests/gen_deflate.py build/test/deflate $(INFLATE_PAGES))
	@mkdir -p build/test/img
	python3 tests/gen_images.py build/test/img > build/test/img/manifest
	build/test/test_image build/test/img
	$(B)/jsrun tests/engine.js | grep -v '^\[' | tee /dev/stderr | grep -qx 'engine: ok'
	build/test/test_dom tests/dom/*.html
	$(B)/tlsbench 50 kat
	@if openssl version > /dev/null 2>&1; then sh tests/test_pss.sh build/test/test_pss \
		&& python3 tests/test_tls13.py $(B)/ufetch && python3 tests/test_proxy.py $(B)/ufetch; \
		else echo 'no openssl: TLS 1.3 and the proxy not tested'; fi
	python3 tests/test_maillib.py $(B)/mailcli
	python3 tests/test_mailsetup.py $(B)/manxmail

# TARGET=no64: BearSSL's tests of its code for compilers without 64-bit
# integers (tests/test_no64.c, then its certificate tests), and Manx's
test-no64: build/no64/test_no64 build/no64/test_x509
	build/no64/test_no64
	cd $(BEARSSL) && ../../build/no64/test_x509 | tail -3

build/no64/test_no64: tests/test_no64.c $(BR_LIB)
	$(CC) $(BRFLAGS) -w -I$(BEARSSL)/inc -I$(BEARSSL)/src $< $(BR_LIB) -o $@

build/no64/test_x509: $(BEARSSL)/test/test_x509.c $(BR_LIB)
	$(CC) $(BRFLAGS) -w -I$(BEARSSL)/inc -I$(BEARSSL)/src $< $(BR_LIB) -o $@

# the HTML engine under AddressSanitizer + UBSan, fed mutated corpus pages
# (tests/fetch_corpus.sh first). FUZZ_ITERS, FUZZ_SEED to taste.
FUZZ_ITERS ?= 20000
FUZZ_SEED ?= 1
build/fuzz/fuzz_html: tests/fuzz_html.c $(wildcard text/*.c html/*.c style/*.c layout/*.c) os/mem.c os/host/os_time.c net/url.c
	@mkdir -p build/fuzz
	cc -std=c99 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all \
		-DMANX_SVG -Ios -Itext -Ihtml -Istyle -Ilayout -Inet -o $@ $^

build/fuzz/fuzz_image: tests/fuzz_image.c $(wildcard image/*.c) net/inflate.c os/mem.c
	@mkdir -p build/fuzz
	cc -std=c99 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all \
		-DMANX_SVG -Ios -Inet -Iimage -o $@ $^ -lm

# manxmail's IMAP reader and MIME, a server's mutated transcripts through
# a stand-in connection
build/fuzz/fuzz_mail: tests/fuzz_mail.c $(filter-out mail/session.c,$(wildcard mail/*.c)) text/utf8.c text/cstab.c os/mem.c
	@mkdir -p build/fuzz
	cc -std=c99 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all \
		-Ios -Inet -Itls -I$(BEARSSL)/inc -Itext -Imail -o $@ $^

# RSS and Atom into HTML (html/feed.c), mutated feeds in random pieces
build/fuzz/fuzz_feed: tests/fuzz_feed.c $(wildcard text/*.c html/*.c style/*.c layout/*.c) os/mem.c os/host/os_time.c net/url.c
	@mkdir -p build/fuzz
	cc -std=c99 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all \
		-Ios -Itext -Ihtml -Istyle -Ilayout -Inet -o $@ $^

fuzz: build/fuzz/fuzz_html build/fuzz/fuzz_image build/fuzz/fuzz_mail build/fuzz/fuzz_feed
	build/fuzz/fuzz_html $(FUZZ_ITERS) $(FUZZ_SEED) build/corpus/*.html
	@mkdir -p build/test/img
	python3 tests/gen_images.py build/test/img > build/test/img/manifest
	build/fuzz/fuzz_image $(FUZZ_ITERS) $(FUZZ_SEED) build/test/img
	build/fuzz/fuzz_mail $(FUZZ_ITERS) $(FUZZ_SEED)
	build/fuzz/fuzz_feed $(FUZZ_ITERS) $(FUZZ_SEED)

# before a push: the tests, then both fuzzers a while (c1492af broke
# wide grids with every test passing; only fuzzing showed it)
CHECK_ITERS ?= 3000
check: test build/fuzz/fuzz_html build/fuzz/fuzz_image build/fuzz/fuzz_mail build/fuzz/fuzz_feed
	@if ls build/corpus/*.html > /dev/null 2>&1; then \
		for s in 1 2 3; do \
			build/fuzz/fuzz_html $(CHECK_ITERS) $$s build/corpus/*.html || exit 1; \
		done; \
	else \
		echo "check: no build/corpus (tests/fetch_corpus.sh): no HTML fuzzing"; \
	fi
	@mkdir -p build/test/img
	python3 tests/gen_images.py build/test/img > build/test/img/manifest
	build/fuzz/fuzz_image $(CHECK_ITERS) 1 build/test/img
	build/fuzz/fuzz_mail $(CHECK_ITERS)0 1
	build/fuzz/fuzz_feed $(CHECK_ITERS) 1

# the HTML5 tree-construction tests (tests/fetch_html5lib.sh first): a
# score per test file, not pass/fail (our tree builder leaves out parts of
# HTML5 on purpose; see html/tree.h). H5V=N shows N failures.
H5V ?= 0
html5lib: $(B)/uparse
	python3 tests/html5lib_tree.py $(B)/uparse build/wpt/html/syntax/parsing -v $(H5V)

clean:
	rm -rf build

.PHONY: all clean test fuzz check html5lib
-include $(shell find build -name '*.d' 2>/dev/null)
