include /opt/fpp/src/makefiles/common/setup.mk

all: libfpp-plugin-wiz.so
debug: all

OBJECTS_fpp_wiz_so += src/wizPlugin.o src/core/WizProtocol.o src/core/WizSocket.o src/core/WizSender.o src/core/WizDevice.o
LIBS_fpp_wiz_so += -L/opt/fpp/src -lfpp -ljsoncpp
CXXFLAGS_src/wizPlugin.o += -I/opt/fpp/src

%.o: %.cpp Makefile
	$(CCACHE) $(CC) $(CFLAGS) $(CXXFLAGS) $(CXXFLAGS_$@) -c $< -o $@

libfpp-plugin-wiz.so: $(OBJECTS_fpp_wiz_so) /opt/fpp/src/libfpp.so
	$(CCACHE) $(CC) -shared $(CFLAGS_$@) $(OBJECTS_fpp_wiz_so) $(LIBS_fpp_wiz_so) $(LDFLAGS) -o $@

clean:
	rm -f libfpp-plugin-wiz.so $(OBJECTS_fpp_wiz_so) src/*.d src/core/*.d
