# Builds inside circle-stdlib: pi/install.sh copies this directory to circle-stdlib/samples/v32pi, stages the
# console core and the BIOS there, then:  cd circle-stdlib/samples/v32pi && make
ifeq ($(wildcard ../../Config.mk),)
$(error ../../Config.mk not found: circle-stdlib is not configured. Run ./configure and make in the circle-stdlib directory first, and build here only as circle-stdlib/samples/v32pi (see docs/PI-BUILD.md))
endif
include ../../Config.mk

CORE    = stage/DesktopEmulator/ConsoleLogic
OBJS    = main.o kernel.o $(patsubst %.cpp,%.o,$(wildcard $(CORE)/*.cpp))

include $(CIRCLEHOME)/Rules.mk

INCLUDE  := $(CIRCLE_STDLIB_INCLUDES) $(INCLUDE)
LIBS     := $(CIRCLE_STDLIB_LIBS) $(CIRCLEHOME)/lib/sound/libsound.a
ifeq ($(wildcard $(CIRCLEHOME)/lib/sound/libsound.a),)
$(error libsound.a is not built: run  make -C $(CIRCLEHOME)/lib/sound  (with the same Config.mk), then build again)
endif
CPPFLAGS += -std=c++17 -Istage/DesktopEmulator -Iinc -O2 -Wno-sign-compare -Wno-unused-parameter
ifneq ($(wildcard cart.v32),)
CPPFLAGS += -DEMBED_CART
endif

kernel.o: bios.v32 $(wildcard cart.v32) $(wildcard inc/*.hpp)

-include $(DEPS)
