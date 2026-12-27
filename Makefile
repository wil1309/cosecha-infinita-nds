#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------

ifeq ($(strip $(DEVKITARM)),)
$(error "Please set DEVKITARM in your environment. export DEVKITARM=<path to>devkitARM")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITARM)/nds_rules

#---------------------------------------------------------------------------------
TARGET		:=	CosechaInfinita
BUILD		:=	build
SOURCES		:=	source
INCLUDES	:=	source

GAME_TITLE	:=	Cosecha Infinita
GAME_SUBTITLE1	:=	Hacienda Biscucuy
GAME_SUBTITLE2	:=	10 Mundos 40 Niveles
GAME_ICON	:=	$(TOPDIR)/icon.bmp
ICON		:=	$(TOPDIR)/icon.bmp

LIBDIRS		:=	$(LIBNDS)
LIBPATHS	:=	$(foreach dir,$(LIBDIRS),-L$(dir)/lib)
INCLUDE		:=	$(foreach dir,$(LIBDIRS),-I$(dir)/include)

ARCH		:=	-mthumb -mthumb-interwork
CFLAGS		:=	-g -Wall -O2 -march=armv5te -mtune=arm946e-s -fomit-frame-pointer -ffast-math $(ARCH) $(INCLUDE) -DARM9
CFLAGS		+=	$(foreach dir,$(INCLUDES),-I$(TOPDIR)/$(dir))
LDFLAGS		:=	-specs=ds_arm9.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map)
LIBS		:=	-lfat -lnds9 -lm

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
OFILES		:=	$(CFILES:.c=.o)

OUTPUT		:=	$(CURDIR)/$(TARGET)

.PHONY: all clean

all: $(BUILD)
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

$(BUILD):
	@mkdir -p $@

ifneq ($(BUILD),$(notdir $(CURDIR)))

export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir))
export DEPSDIR	:=	$(CURDIR)/$(BUILD)

export TOPDIR
export OUTPUT
export TARGET
export GAME_TITLE
export GAME_SUBTITLE1
export GAME_SUBTITLE2
export GAME_ICON
export ICON
export OFILES
export LDFLAGS
export LIBS
export LIBPATHS
export INCLUDE

all: $(OUTPUT).nds

$(OUTPUT).nds: $(OUTPUT).elf

$(OUTPUT).elf: $(OFILES)

%.o: %.c
	$(CC) -MMD -MP -MF $(DEPSDIR)/$*.d $(CFLAGS) -c $< -o $@

else

DEPENDS := $(OFILES:.o=.d)

$(OUTPUT).elf: $(OFILES)
	$(CC) $(LDFLAGS) $(OFILES) $(LIBPATHS) $(LIBS) -o $@

-include $(DEPENDS)

endif

clean:
	@rm -fr $(BUILD) $(TARGET).nds $(TARGET).elf $(TARGET).arm9
