# Built by hyprpm from the repository's root (see ../hyprpm.toml), with
# PKG_CONFIG_PATH pointed at the headers of the running Hyprland.
#
# -fno-gnu-unique, as for HyprWindowShade (see ../Makefile): without it glibc
# never unloads the plugin, and `hyprctl plugin load` hands back the old build.
LUA_PKG := $(firstword $(foreach p,lua5.5 lua-5.5 lua55 lua,\
             $(shell pkg-config --exists $(p) && echo $(p))))

TARGET   := CustardBars.so
SRC      := $(wildcard *.cpp)
CXXFLAGS ?= -O2
override CXXFLAGS += -shared -fPIC -std=c++2b -Wno-c++11-narrowing
INCLUDES := `pkg-config --cflags pixman-1 libdrm hyprland pangocairo libinput libudev wayland-server xkbcommon $(LUA_PKG)`

ifeq ($(CXX),g++)
    EXTRA_FLAGS := -fno-gnu-unique
else
    EXTRA_FLAGS :=
endif

all: $(TARGET)

$(TARGET): $(SRC) $(wildcard *.hpp)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $(EXTRA_FLAGS) $(INCLUDES) $(SRC) -o $@

clean:
	rm -f $(TARGET)

.PHONY: all clean
