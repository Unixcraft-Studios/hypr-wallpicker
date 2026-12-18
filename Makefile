CC ?= cc
CMAKE ?= cmake
PKG_CONFIG ?= pkg-config
WAYLAND_SCANNER ?= wayland-scanner
BACKEND ?= x11

ifeq ($(BACKEND),x11)
GLFW_X11 := ON
GLFW_WAYLAND := OFF

else ifeq ($(BACKEND),wayland)
GLFW_X11 := OFF
GLFW_WAYLAND := ON

else ifeq ($(BACKEND),both)
GLFW_X11 := ON
GLFW_WAYLAND := ON

else
$(error Invalid BACKEND '$(BACKEND)': use x11, wayland, or both)
endif

BUILD := build/$(BACKEND)
TARGET := $(BUILD)/wallpicker
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin

RAYLIB_DIR := vendor/raylib
RAYLIB_BUILD := $(BUILD)/raylib
RAYLIB_LIB := $(RAYLIB_BUILD)/raylib/libraylib.a

SRC := \
	src/main.c \
	src/app.c \
	src/apply.c \
	src/fs.c \
	src/wallpaper.c \
	src/ui.c \
	src/render.c
CPPFLAGS := -Iinclude -I$(RAYLIB_DIR)/src
CFLAGS := -O2 -ffunction-sections -fdata-sections -Wall -Wextra -Werror
DEBUG_CFLAGS := -O0 -g3 -Wall -Wextra -Werror
LDFLAGS := -Wl,--gc-sections
LDLIBS := -lm -ldl -lpthread -lrt

ifeq ($(GLFW_X11),ON)
SRC += src/x11.c src/x11_state.c src/wallpaper_image.c
CPPFLAGS += -DWALLPICKER_X11 $(shell $(PKG_CONFIG) --cflags x11 xrandr)
LDLIBS += -lX11 -lXrandr
endif

ifeq ($(GLFW_WAYLAND),ON)
SRC += src/wayland.c
CPPFLAGS += -DWALLPICKER_WAYLAND -I$(BUILD) -I$(RAYLIB_DIR)/src/external/glfw/include \
	$(shell $(PKG_CONFIG) --cflags wayland-client)
LDFLAGS += -Wl,--wrap=glfwDefaultWindowHints
LDLIBS += $(shell $(PKG_CONFIG) --libs wayland-client)
PROTOCOL := $(BUILD)/wlr-layer-shell-unstable-v1
LAYER_SHELL_XML := $(shell $(PKG_CONFIG) --variable=pkgdatadir wlr-protocols)/unstable/wlr-layer-shell-unstable-v1.xml
PROTOCOL_OBJ := $(PROTOCOL)-protocol.o
endif

OBJ := $(SRC:src/%.c=$(BUILD)/%.o) $(PROTOCOL_OBJ)

.PHONY: all wallpicker debug clean clean-all install uninstall reinstall raylib
all: wallpicker

wallpicker: $(TARGET)
	cmp -s $(TARGET) $@ || cp $(TARGET) $@

$(RAYLIB_LIB): $(RAYLIB_DIR)/CMakeLists.txt
	$(CMAKE) -S $(RAYLIB_DIR) -B $(RAYLIB_BUILD) \
		-DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_C_FLAGS="-ffunction-sections -fdata-sections" \
		-DBUILD_SHARED_LIBS=OFF \
		-DCMAKE_POLICY_VERSION_MINIMUM=3.10 \
		-DBUILD_EXAMPLES=OFF \
		-DCUSTOMIZE_BUILD=ON \
		-DGLFW_BUILD_X11=$(GLFW_X11) \
		-DGLFW_BUILD_WAYLAND=$(GLFW_WAYLAND) \
		-DSUPPORT_FILEFORMAT_JPG=ON \
		-DSUPPORT_MODULE_RAUDIO=OFF \
		-DSUPPORT_MODULE_RMODELS=OFF
	$(CMAKE) --build $(RAYLIB_BUILD) --parallel
	touch $@

raylib: $(RAYLIB_LIB)

$(BUILD)/%.o: src/%.c
	mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

ifeq ($(GLFW_WAYLAND),ON)
$(PROTOCOL)-client-protocol.h: $(LAYER_SHELL_XML)
	mkdir -p $(BUILD)
	$(WAYLAND_SCANNER) client-header $< $@

$(PROTOCOL)-protocol.c: $(LAYER_SHELL_XML)
	mkdir -p $(BUILD)
	$(WAYLAND_SCANNER) private-code $< $@

$(BUILD)/wayland.o: $(PROTOCOL)-client-protocol.h

$(PROTOCOL)-protocol.o: $(PROTOCOL)-protocol.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@
endif


$(TARGET): $(OBJ) $(RAYLIB_LIB)
	$(CC) $(OBJ) $(RAYLIB_LIB) -o $@ $(LDFLAGS) $(LDLIBS)


debug:
	$(MAKE) BACKEND=$(BACKEND) clean
	$(MAKE) BACKEND=$(BACKEND) CFLAGS='$(DEBUG_CFLAGS)' all


install: $(TARGET)
	install -d $(DESTDIR)$(BINDIR)
	install -m 755 $(TARGET) $(DESTDIR)$(BINDIR)/wallpicker


uninstall:
	rm -f $(DESTDIR)$(BINDIR)/wallpicker


reinstall: install


clean:
	rm -f $(BUILD)/*.o $(BUILD)/*.d $(BUILD)/*-protocol.[ch] $(TARGET) wallpicker


clean-all:
	rm -rf build
	rm -f wallpicker

-include $(OBJ:.o=.d)
