#----------------------------------------------------------------------------
# Postal-PS3 -- POSTAL (Running With Scissors, 1997) en PS3 homebrew (PSL1GHT)
#
#   make -C ps3 -j16      -> postal-ps3-<version>.pkg (el que se instala)
#   make -C ps3 PS3_TEST=1 -> postal-ps3-test-<version>.pkg (build de prueba)
#   make -C ps3 clean
#   make -C ps3 verify    -> patch level del arbol y del PKG armado
#   make -C ps3 check-toolchain
#
# La capa de plataforma es nativa (sin SDL): RSPiX/Src/BLUE/ps3 y
# RSPiX/Src/CYAN/ps3. El resto del juego compila tal cual, igual que con el
# makefile de Linux de la raiz.
#
# El empaquetado (.elf -> .self -> .pkg) lo hace ppu_rules con sus pattern
# rules: no hacerlo a mano (se saltea el strip + sprxlinker y el
# package_finalize, y el PKG instala pero no corre).
#----------------------------------------------------------------------------

ifeq ($(strip $(PS3DEV)),)
$(error PS3DEV no esta seteado. Hace: export PS3DEV=/usr/local/ps3dev PSL1GHT=/usr/local/ps3dev)
endif
export PSL1GHT ?= $(PS3DEV)

include $(PS3DEV)/ppu_rules

#----------------------------------------------------------------------------
# Identidad del paquete
#
# APPID: EXACTAMENTE 9 caracteres (3.15). ':=' y no '?=': ppu_rules define
# TITLE y APPID con '?=' antes que esto (3.16).
#----------------------------------------------------------------------------
TARGET     := postal-ps3
TITLE      := POSTAL
APPID      := POSTALPS3
CONTENTID  := UP0001-$(APPID)_00-0000000000000000

PKGFILES   := $(CURDIR)/pkgfiles
ICON0      := $(CURDIR)/ICON0.PNG

# Version de los releases (el nombre del PKG, el log y VERSION.TXT); el
# PATCHLEVEL sigue contando los patches.
VERSION    := 1.0
PATCHLEVEL := $(shell cat $(CURDIR)/PATCHLEVEL 2>/dev/null || echo 0)
OUT_PKG    := postal-ps3-$(VERSION).pkg

# Patch 33: el codigo del juego (el de RWS y la capa de PS3) vive en src/.
ROOT       := $(abspath $(CURDIR)/../src)
OBJDIR     := $(CURDIR)/obj

# Build de prueba para recorrer el juego entero (make -C ps3 PS3_TEST=1):
# el Dude no recibe danio, tiene todas las armas con municion infinita,
# sus armas matan de un tiro y L3 pasa al nivel
# siguiente sin cumplir el objetivo. Mismo APPID (se instala encima del
# normal, sin tocar los datos); objetos aparte para no mezclar builds.
PS3_TEST ?= 0
ifeq ($(PS3_TEST),1)
TARGET     := postal-ps3-test
OUT_PKG    := postal-ps3-test-$(VERSION).pkg
OBJDIR     := $(CURDIR)/obj-test
BUILDDIR   := $(CURDIR)/build-test
TITLE      := POSTAL (TEST)
endif

CC  := ppu-gcc
CXX := ppu-g++
LD  := ppu-g++

#----------------------------------------------------------------------------
# Fuentes: las mismas listas del makefile de Linux, con la capa de
# plataforma de PS3 en lugar de BLUE/unix y CYAN/Unix/uDialog.
#----------------------------------------------------------------------------
GAME_SRCS := \
	AnimThing.cpp ball.cpp barrel.cpp bouy.cpp character.cpp chunk.cpp \
	deathWad.cpp demon.cpp dispenser.cpp doofus.cpp dude.cpp explode.cpp \
	fire.cpp fireball.cpp firebomb.cpp flag.cpp flagbase.cpp grenade.cpp \
	heatseeker.cpp hood.cpp item3d.cpp mine.cpp napalm.cpp navnet.cpp \
	ostrich.cpp person.cpp PowerUp.cpp pylon.cpp rocket.cpp sentry.cpp \
	SndRelay.cpp SoundThing.cpp thing.cpp Thing3d.cpp trigger.cpp warp.cpp \
	weapon.cpp alphablitforpostal.cpp Anim3D.cpp BufQ.cpp bulletFest.cpp \
	camera.cpp crawler.cpp cutscene.cpp encrypt.cpp gameedit.cpp \
	GameSettings.cpp grip.cpp IdBank.cpp InputSettings.cpp \
	InputSettingsDlg.cpp keys.cpp Log.cpp logtab.cpp MemFileFest.cpp \
	MenuSettings.cpp MenuTrans.cpp net.cpp NetBrowse.cpp NetClient.cpp \
	NetDlg.cpp netmsgr.cpp NetServer.cpp organ.cpp Personatorium.cpp \
	ProtoBSDIP.cpp realm.cpp scene.cpp ps3gpuscene.cpp score.cpp settings.cpp smash.cpp \
	socket.cpp StockPile.cpp TexEdit.cpp toolbar.cpp TriggerRegions.cpp \
	update.cpp yatime.cpp aivars.cpp band.cpp credits.cpp game.cpp input.cpp \
	localize.cpp main.cpp menus.cpp play.cpp SampleMaster.cpp title.cpp

RSPIX_SRCS := \
	RSPiX/Src/GREEN/Hot/hot.cpp \
	RSPiX/Src/GREEN/Image/Image.cpp \
	RSPiX/Src/GREEN/Image/Imagecon.cpp \
	RSPiX/Src/GREEN/Image/ImageFile.cpp \
	RSPiX/Src/GREEN/InputEvent/InputEvent.cpp \
	RSPiX/Src/GREEN/Mix/mix.cpp \
	RSPiX/Src/GREEN/Mix/MixBuf.cpp \
	RSPiX/Src/GREEN/Image/pal.cpp \
	RSPiX/Src/GREEN/Image/PalFile.cpp \
	RSPiX/Src/GREEN/Sample/sample.cpp \
	RSPiX/Src/GREEN/Snd/snd.cpp \
	RSPiX/Src/GREEN/SndFx/SndFx.cpp \
	RSPiX/Src/GREEN/Task/task.cpp \
	RSPiX/Src/GREEN/3D/pipeline.cpp \
	RSPiX/Src/GREEN/3D/render.cpp \
	RSPiX/Src/GREEN/3D/types3d.cpp \
	RSPiX/Src/GREEN/3D/zbuffer.cpp \
	RSPiX/Src/GREEN/BLiT/alphablit.cpp \
	RSPiX/Src/GREEN/BLiT/BLIT.cpp \
	RSPiX/Src/GREEN/BLiT/BLITINIT.cpp \
	RSPiX/Src/GREEN/BLiT/BLiTT.cpp \
	RSPiX/Src/GREEN/BLiT/CFNT.cpp \
	RSPiX/Src/GREEN/BLiT/Fspr1.cpp \
	RSPiX/Src/GREEN/BLiT/FSPR8.cpp \
	RSPiX/Src/GREEN/BLiT/line.cpp \
	RSPiX/Src/GREEN/BLiT/mono.cpp \
	RSPiX/Src/GREEN/BLiT/Rotate96.cpp \
	RSPiX/Src/GREEN/BLiT/RPrint.cpp \
	RSPiX/Src/GREEN/BLiT/ScaleFlat.cpp \
	RSPiX/Src/ORANGE/GameLib/ANIMSPRT.cpp \
	RSPiX/Src/ORANGE/Attribute/attribute.cpp \
	RSPiX/Src/ORANGE/GUI/btn.cpp \
	RSPiX/Src/ORANGE/Channel/channel.cpp \
	RSPiX/Src/ORANGE/color/colormatch.cpp \
	RSPiX/Src/ORANGE/DirtRect/DirtRect.cpp \
	RSPiX/Src/ORANGE/color/dithermatch.cpp \
	RSPiX/Src/ORANGE/GUI/dlg.cpp \
	RSPiX/Src/ORANGE/GUI/edit.cpp \
	RSPiX/Src/ORANGE/File/file.cpp \
	RSPiX/Src/ORANGE/QuickMath/FixedPoint.cpp \
	RSPiX/Src/ORANGE/GUI/guiItem.cpp \
	RSPiX/Src/ORANGE/IFF/iff.cpp \
	RSPiX/Src/ORANGE/ImageTools/lasso.cpp \
	RSPiX/Src/ORANGE/Laymage/laymage.cpp \
	RSPiX/Src/ORANGE/GUI/ListBox.cpp \
	RSPiX/Src/ORANGE/GUI/ListContents.cpp \
	RSPiX/Src/ORANGE/Meter/meter.cpp \
	RSPiX/Src/ORANGE/MsgBox/MsgBox.cpp \
	RSPiX/Src/ORANGE/GUI/MultiBtn.cpp \
	RSPiX/Src/ORANGE/MultiGrid/MultiGrid.cpp \
	RSPiX/Src/ORANGE/MultiGrid/MultiGridIndirect.cpp \
	RSPiX/Src/ORANGE/GUI/ProcessGui.cpp \
	RSPiX/Src/ORANGE/Debug/profile.cpp \
	RSPiX/Src/ORANGE/GUI/PushBtn.cpp \
	RSPiX/Src/ORANGE/QuickMath/QuickMath.cpp \
	RSPiX/Src/ORANGE/GameLib/Region.cpp \
	RSPiX/Src/ORANGE/RString/rstring.cpp \
	RSPiX/Src/ORANGE/GUI/scrollbar.cpp \
	RSPiX/Src/ORANGE/GameLib/SHAPES.cpp \
	RSPiX/Src/ORANGE/Parse/SimpleBatch.cpp \
	RSPiX/Src/ORANGE/GameLib/SPRITE.cpp \
	RSPiX/Src/ORANGE/str/str.cpp \
	RSPiX/Src/ORANGE/GUI/txt.cpp \
	RSPiX/Src/CYAN/Unix/uColors.cpp \
	RSPiX/Src/CYAN/Unix/uPath.cpp

WISHPIX_SRCS := \
	WishPiX/Menu/menu.cpp \
	WishPiX/Prefs/prefline.cpp \
	WishPiX/Prefs/prefs.cpp \
	WishPiX/ResourceManager/resmgr.cpp \
	WishPiX/Spry/spry.cpp

# Capa de plataforma de PS3 (nuestra).
PS3_CXX_SRCS := \
	RSPiX/Src/BLUE/ps3/Bdebug.cpp \
	RSPiX/Src/BLUE/ps3/Bdisp.cpp \
	RSPiX/Src/BLUE/ps3/Bjoy.cpp \
	RSPiX/Src/BLUE/ps3/Bkey.cpp \
	RSPiX/Src/BLUE/ps3/Bmain.cpp \
	RSPiX/Src/BLUE/ps3/Bmouse.cpp \
	RSPiX/Src/BLUE/ps3/Bsound.cpp \
	RSPiX/Src/BLUE/ps3/Btime.cpp \
	RSPiX/Src/CYAN/ps3/uDialog.cpp

PS3_C_SRCS := \
	RSPiX/Src/BLUE/ps3/ps3_log.c \
	RSPiX/Src/BLUE/ps3/ps3_prof.c \
	RSPiX/Src/BLUE/ps3/ps3_pad.c \
	RSPiX/Src/BLUE/ps3/ps3_debug.c

# ps3_gpu.c va aparte: -O1 -fno-inline (los stubs de syscall de PSL1GHT no
# sobreviven al inlining agresivo, 4.2). ps3_spu3d.c y ps3_band.c tambien llaman a lv2.
PS3_GPU_SRCS := RSPiX/Src/BLUE/ps3/ps3_gpu.c RSPiX/Src/BLUE/ps3/ps3_spu3d.c RSPiX/Src/BLUE/ps3/ps3_band.c

ENGINE_OBJS := $(addprefix $(OBJDIR)/,$(GAME_SRCS:.cpp=.o) $(RSPIX_SRCS:.cpp=.o) $(WISHPIX_SRCS:.cpp=.o))
PS3_CXX_OBJS := $(addprefix $(OBJDIR)/,$(PS3_CXX_SRCS:.cpp=.o))
PS3_C_OBJS   := $(addprefix $(OBJDIR)/,$(PS3_C_SRCS:.c=.o))
PS3_OBJS    := $(PS3_CXX_OBJS) $(PS3_C_OBJS)
GPU_OBJS    := $(addprefix $(OBJDIR)/,$(PS3_GPU_SRCS:.c=.o))
# El programa del SPU de los personajes 3D (ps3/spu/spu3d.c, patch 16),
# con spu-gcc, dentro del EBOOT como el simbolo spu3d_elf (ps3_spu3d.c).
SPU_CC      := $(PS3DEV)/spu/bin/spu-gcc
SPU3D_ELF   := $(OBJDIR)/spu/spu3d.elf
SPU3D_OBJ   := $(OBJDIR)/spu/spu3d_elf.o

OBJS        := $(ENGINE_OBJS) $(PS3_OBJS) $(GPU_OBJS) $(SPU3D_OBJ)

#----------------------------------------------------------------------------
# Flags
#----------------------------------------------------------------------------
INCLUDES := \
	-I$(ROOT) \
	-I$(abspath $(CURDIR)/..) \
	-I$(ROOT)/RSPiX \
	-I$(ROOT)/RSPiX/Inc \
	-I$(ROOT)/RSPiX/Src \
	-I$(ROOT)/RSPiX/Src/BLUE \
	-I$(ROOT)/RSPiX/Src/BLUE/unix \
	-I$(ROOT)/RSPiX/Src/BLUE/ps3 \
	-I$(ROOT)/RSPiX/Src/CYAN \
	-I$(ROOT)/RSPiX/Src/CYAN/Unix \
	-I$(ROOT)/RSPiX/Src/ORANGE \
	-I$(ROOT)/RSPiX/Src/ORANGE/CDT \
	-I$(ROOT)/RSPiX/Src/ORANGE/GameLib \
	-I$(ROOT)/RSPiX/Src/ORANGE/File \
	-I$(ROOT)/RSPiX/Src/ORANGE/Multigrid \
	-I$(ROOT)/RSPiX/Src/GREEN/Image \
	-I$(ROOT)/WishPiX \
	-I$(ROOT)/WishPiX/Spry \
	$(LIBPSL1GHT_INC) -I$(PORTLIBS)/include

# -fsigned-char: el juego se escribio para x86 (char con signo); en PPC es
# sin signo (3.27). Igual que el makefile de Linux.
DEFINES := -DPLATFORM_UNIX -DPLATFORM_PS3 -DLOCALE=US -DTARGET=POSTAL_2015 \
	-DALLOW_TWINSTICK -DNDEBUG -D_NDEBUG \
	-DPS3_APPID=\"$(APPID)\" -DPS3_PATCHLEVEL=$(PATCHLEVEL) -DPS3_VERSION=\"$(VERSION)\"
ifeq ($(PS3_TEST),1)
DEFINES += -DPS3_TEST
endif

# Patch 24: por defecto el build de release (sin -finstrument-functions,
# que cuesta en cada llamada). El rastro de crash con funciones es
# make -C ps3 PS3_DEBUG=1 (ver FTRACE_OBJS). En los dos, el log, el rastro y
# los .txt de prueba solo con USRDIR/logs.txt.
PS3_DEBUG ?= 0
ifeq ($(PS3_DEBUG),1)
DEFINES += -DPS3_DEBUG
endif

BASEFLAGS := $(MACHDEP) -O2 -fsigned-char -MMD -MP $(DEFINES) $(INCLUDES)

# El motor es codigo de 1997 con sus avisos: se silencian como en Linux.
ENGINE_CXXFLAGS := $(BASEFLAGS) $(CXXFLAGS_INIT) -w

# La TOC es de 64 KB y con todo el juego la .got pasa de 0x13000 (3.100).
# ppu-gcc 7.2 no tiene -mcmodel y hay que linkear con --no-multi-toc (con
# varias TOC el binario crashea al arrancar), asi que el codigo que no es
# camino caliente se compila con -mminimal-toc. Quedan con la TOC normal el
# blit de sprites, el 3D y el mezclador de audio, que corren todo el frame.
FASTTOC_DIRS := RSPiX/Src/GREEN/BLiT RSPiX/Src/GREEN/3D RSPiX/Src/GREEN/Mix
MINTOC_OBJS  := $(filter-out $(foreach d,$(FASTTOC_DIRS),$(OBJDIR)/$(d)/%),$(ENGINE_OBJS))
$(MINTOC_OBJS): ENGINE_CXXFLAGS += -mminimal-toc

#----------------------------------------------------------------------------
# Build de desarrollo (make -C ps3 PS3_DEBUG=1): rastro de crash
# (ps3_debug.c, 3.201). El codigo del juego, WishPiX y ORANGE van con
# -finstrument-functions; el blit, el 3D y el mezclador no (corren todo el
# frame). Objetos de otro build: rm -rf ps3/obj antes de cambiar.
#----------------------------------------------------------------------------
ifeq ($(PS3_DEBUG),1)
FTRACE_OBJS := $(addprefix $(OBJDIR)/,$(GAME_SRCS:.cpp=.o) $(WISHPIX_SRCS:.cpp=.o)) \
	$(filter $(OBJDIR)/RSPiX/Src/ORANGE/%,$(ENGINE_OBJS))
# Sin las plantillas de libstdc++ (std::wstring y compania): llenan el
# anillo con miles de llamadas cortas y tapan las del juego.
$(FTRACE_OBJS): ENGINE_CXXFLAGS += -finstrument-functions \
	-finstrument-functions-exclude-file-list=include/c++/
endif
# Nuestro codigo con avisos, que son los que importan.
PS3_CXXFLAGS    := $(BASEFLAGS) $(CXXFLAGS_INIT) -Wall -Wno-unused-variable -Wno-unused-function
PS3_CFLAGS      := $(BASEFLAGS) -std=gnu99 -Wall -Wno-unused-variable -Wno-unused-function
GPU_CFLAGS      := $(filter-out -O2,$(PS3_CFLAGS)) -O1 -fno-inline

# -lrt y -llv2 OBLIGATORIAS (3.1): sin ellas linkea, instala y no llega a main().
LIBS := -lgcm_sys -lrsx -lsysutil -lio -laudio -lnet -lrt -llv2 -lm

#----------------------------------------------------------------------------
# Reglas
#----------------------------------------------------------------------------
.PHONY: all clean verify check-toolchain check-toc crash

all: $(TARGET).pkg
	@cp $(TARGET).gnpdrm.pkg $(OUT_PKG)
	@echo ""
	@echo "Postal-PS3 $(VERSION) (patch $(PATCHLEVEL))"
	@echo "PKG a instalar: $(CURDIR)/$(OUT_PKG)"
	@ls -la $(OUT_PKG)

$(OBJDIR)/%.o: $(ROOT)/%.cpp
	@mkdir -p $(dir $@)
	@echo "[c++] $*.cpp"
	@$(CXX) $(ENGINE_CXXFLAGS) -c $< -o $@

$(PS3_CXX_OBJS): $(OBJDIR)/%.o: $(ROOT)/%.cpp
	@mkdir -p $(dir $@)
	@echo "[ps3] $*.cpp"
	@$(CXX) $(PS3_CXXFLAGS) -c $< -o $@

$(PS3_C_OBJS): $(OBJDIR)/%.o: $(ROOT)/%.c
	@mkdir -p $(dir $@)
	@echo "[ps3] $*.c"
	@$(CC) $(PS3_CFLAGS) -c $< -o $@

$(GPU_OBJS): $(OBJDIR)/%.o: $(ROOT)/%.c
	@mkdir -p $(dir $@)
	@echo "[gpu] $*.c"
	@$(CC) $(GPU_CFLAGS) -c $< -o $@

$(SPU3D_ELF): $(CURDIR)/spu/spu3d.c $(CURDIR)/spu/spu3d.h $(CURDIR)/spu/spu3d_raster.h
	@mkdir -p $(dir $@)
	@echo "[spu] ps3/spu/spu3d.c"
	@$(SPU_CC) -O2 -Wall -fwrapv -mdual-nops -I$(PSL1GHT)/spu/include $< -L$(PSL1GHT)/spu/lib -lsputhread -o $@

$(SPU3D_OBJ): $(SPU3D_ELF)
	@printf '\t.section .rodata\n\t.align 7\n\t.global spu3d_elf\nspu3d_elf:\n\t.incbin "%s"\n\t.global spu3d_elf_end\nspu3d_elf_end:\n' '$<' > $(@:.o=.S)
	@$(AS) $(@:.o=.S) -o $@

# El patch level va en la primera linea del log: recompilar ps3_log.o
# cuando cambia (si no, el log mostraria el patch anterior).
$(OBJDIR)/RSPiX/Src/BLUE/ps3/ps3_log.o: $(CURDIR)/PATCHLEVEL $(CURDIR)/Makefile

$(TARGET).elf: $(OBJS)
	@echo "[ld] $@"
	@$(LD) $(MACHDEP) $(OBJS) $(LIBPSL1GHT_LIB) -L$(PORTLIBS)/lib $(LIBS) -Wl,--no-multi-toc -o $@
	@$(MAKE) --no-print-directory check-toc

# .got < 0x10000 y cero stubs r2off (3.100): si no, el build falla aca.
check-toc:
	@got=`ppu-size -A $(TARGET).elf | awk '$$1==".got"{print $$2}'`; \
	 r2=`ppu-nm $(TARGET).elf | grep -c r2off`; \
	 printf "[toc] .got = 0x%x (limite 0x10000), stubs r2off = %s\n" $$got $$r2; \
	 if [ $$got -ge 65536 ] || [ $$r2 -ne 0 ]; then echo "[toc] FALLO: la TOC no entra"; rm -f $(TARGET).elf; exit 1; fi

#----------------------------------------------------------------------------
# Contenido del PKG
#
# pkgfiles/ replica el PKG (no su USRDIR): ppu_rules hace
#   cp -rf $(PKGFILES)/* $(BUILDDIR)/pkg/
# El PKG trae POSTAL.DEF (la configuracion de fabrica para la PS3) y las
# carpetas res/ y title/ vacias, lo unico que el usuario llena por FTP. No
# trae POSTAL.INI: asi una actualizacion no pisa la configuracion del
# usuario; el juego copia POSTAL.DEF si no hay POSTAL.INI (Bmain.cpp).
#----------------------------------------------------------------------------
$(PKGFILES)/USRDIR/VERSION.TXT: $(CURDIR)/PATCHLEVEL $(CURDIR)/Makefile
	@mkdir -p $(PKGFILES)/USRDIR/res $(PKGFILES)/USRDIR/title
	@rm -f $(PKGFILES)/USRDIR/POSTAL.INI $(CURDIR)/build/pkg/USRDIR/POSTAL.INI $(CURDIR)/build-test/pkg/USRDIR/POSTAL.INI
	@echo "Postal-PS3 $(VERSION) -- patch $(PATCHLEVEL) -- `date +%Y-%m-%d\ %H:%M`" > $@

$(ICON0):
	@echo "No hay ICON0.PNG, generando uno liso de 320x176..."
	@python3 -c "import zlib,struct;w,h=320,176;\
rows=b''.join(b'\x00'+bytes([120,10,10,255])*w for _ in range(h));\
png=lambda t,d:struct.pack('>I',len(d))+t+d+struct.pack('>I',zlib.crc32(t+d));\
open('$(ICON0)','wb').write(b'\x89PNG\r\n\x1a\n'+png(b'IHDR',struct.pack('>IIBBBBB',w,h,8,6,0,0,0))+png(b'IDAT',zlib.compress(rows))+png(b'IEND',b''))"

$(TARGET).pkg: $(PKGFILES)/USRDIR/VERSION.TXT $(ICON0)

#----------------------------------------------------------------------------
# Diagnostico
#----------------------------------------------------------------------------
verify:
	@echo "arbol: $(VERSION), patch $(PATCHLEVEL)"
	@if [ -f $(PKGFILES)/USRDIR/VERSION.TXT ]; then echo "PKG:   `cat $(PKGFILES)/USRDIR/VERSION.TXT`"; else echo "PKG:   (sin armar)"; fi
	@if [ -f $(OUT_PKG) ]; then ls -la $(OUT_PKG); fi

# Nombres para las direcciones de un [crash] del log (build con PS3_DEBUG=1,
# el mismo .elf que se instalo):
#   make -C ps3 crash LOG=/mnt/c/Users/Ren/Downloads/postal_log.txt
crash:
	@if [ -z "$(LOG)" ]; then echo "uso: make -C ps3 crash LOG=ruta/al/postal_log.txt"; exit 1; fi
	@python3 $(CURDIR)/tools/crashaddr.py $(TARGET).elf "$(LOG)" | ppu-c++filt

check-toolchain:
	@echo "PS3DEV   = $(PS3DEV)"
	@echo "PSL1GHT  = $(PSL1GHT)"
	@$(CXX) --version | head -1
	@echo "APPID    = $(APPID)  (largo: `printf '%s' '$(APPID)' | wc -c`, TIENE que ser 9)"
	@for l in gcm_sys rsx sysutil io audio net rt lv2; do \
	   if [ -f "$(PS3DEV)/ppu/lib/lib$$l.a" ]; then printf "  OK    lib%s.a\n" "$$l"; \
	   else printf "  FALTA lib%s.a\n" "$$l"; fi; done

clean:
	rm -rf $(OBJDIR) $(BUILDDIR)
	rm -f $(TARGET).elf $(TARGET).self $(TARGET).fake.self $(TARGET).pkg $(TARGET).gnpdrm.pkg
	rm -f $(PKGFILES)/USRDIR/VERSION.TXT

-include $(OBJS:.o=.d)
