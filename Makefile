include /opt/fpp/src/makefiles/common/setup.mk

all: libfpp-plugin-smarthome-tools.so
debug: all

# TP-Link (Kasa, Tapo/KLAP), Govee and Tasmota
OBJECTS_tplink = src/tplinkPlugin.o src/TPLinkItem.o src/TPLinkLight.o src/TPLinkSwitch.o src/BaseItem.o src/BaseSwitch.o \
	src/BaseLight.o src/GoveeLight.o src/TasmotaLight.o src/TasmotaSwitch.o src/KasaKLAPItem.o src/KasaKLAPLight.o \
	src/KasaKLAPSwitch.o src/core/KasaProtocol.o src/core/KasaSocket.o src/core/MiniJson.o src/core/RelaySender.o \
	src/core/Klap.o src/core/TapoClient.o
# WiZ
OBJECTS_wiz = src/wiz/wizPlugin.o src/wiz/WizProtocol.o src/wiz/WizSocket.o src/wiz/WizSender.o src/wiz/WizDevice.o

OBJECTS_smarthome_so = src/smarthomePlugin.o $(OBJECTS_tplink) $(OBJECTS_wiz)
LIBS_smarthome_so = -L/opt/fpp/src -lfpp -lcrypto -ljsoncpp
CXXFLAGS_src/smarthomePlugin.o += -I/opt/fpp/src
CXXFLAGS_src/tplinkPlugin.o += -I/opt/fpp/src
CXXFLAGS_src/wiz/wizPlugin.o += -I/opt/fpp/src

%.o: %.cpp Makefile
	$(CCACHE) $(CC) $(CFLAGS) $(CXXFLAGS) $(CXXFLAGS_$@) -c $< -o $@

libfpp-plugin-smarthome-tools.so: $(OBJECTS_smarthome_so) /opt/fpp/src/libfpp.so
	$(CCACHE) $(CC) -shared $(CFLAGS_$@) $(OBJECTS_smarthome_so) $(LIBS_smarthome_so) $(LDFLAGS) -o $@

clean:
	rm -f libfpp-plugin-smarthome-tools.so $(OBJECTS_smarthome_so) src/*.d src/core/*.d src/wiz/*.d
