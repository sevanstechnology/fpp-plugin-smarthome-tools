include /opt/fpp/src/makefiles/common/setup.mk

all: libfpp-plugin-smarthome-tools.so
debug: all

# Device classes from the TP-Link plugin, used by the Kasa/Tapo driver
OBJECTS_items = src/TPLinkItem.o src/TPLinkLight.o src/TPLinkSwitch.o src/BaseItem.o src/BaseSwitch.o 	src/BaseLight.o src/GoveeLight.o src/TasmotaLight.o src/TasmotaSwitch.o src/KasaKLAPItem.o src/KasaKLAPLight.o 	src/KasaKLAPSwitch.o src/core/KasaProtocol.o src/core/KasaSocket.o src/core/MiniJson.o src/core/RelaySender.o 	src/core/Klap.o src/core/TapoClient.o src/core/Tpap.o
# WiZ protocol
OBJECTS_wiz = src/wiz/WizProtocol.o src/wiz/WizSocket.o src/wiz/WizDevice.o
# Smart Home core and drivers
OBJECTS_sh = src/sh/Sender.o src/sh/Device.o src/sh/Net.o src/sh/Registry.o src/sh/Live.o 	src/drivers/KasaDriver.o src/drivers/WizDriver.o src/drivers/NewDrivers.o src/drivers/GoveeDriver.o src/drivers/LifxDriver.o src/drivers/TwinklyDriver.o src/drivers/HttpDrivers.o src/drivers/YeelightDriver.o src/drivers/HueDriver.o src/drivers/WledDriver.o

OBJECTS_smarthome_so = src/shPlugin.o $(OBJECTS_items) $(OBJECTS_wiz) $(OBJECTS_sh)
LIBS_smarthome_so = -L/opt/fpp/src -lfpp -lcrypto -ljsoncpp
CXXFLAGS_src/shPlugin.o += -I/opt/fpp/src

# Each object's header dependencies go to a .d file (-MMD) and are read back
# below, so changing a header (a struct or a virtual function in
# src/sh/Driver.h, say) rebuilds every object that uses it. Without that, an
# upgrade links old and new layouts of the same class together.
%.o: %.cpp Makefile
	$(CCACHE) $(CC) $(CFLAGS) $(CXXFLAGS) $(CXXFLAGS_$@) -MMD -MP -c $< -o $@

-include $(OBJECTS_smarthome_so:.o=.d)

libfpp-plugin-smarthome-tools.so: $(OBJECTS_smarthome_so) /opt/fpp/src/libfpp.so
	$(CCACHE) $(CC) -shared $(CFLAGS_$@) $(OBJECTS_smarthome_so) $(LIBS_smarthome_so) $(LDFLAGS) -o $@

clean:
	rm -f libfpp-plugin-smarthome-tools.so $(OBJECTS_smarthome_so) src/*.d src/core/*.d src/wiz/*.d src/sh/*.d src/drivers/*.d
