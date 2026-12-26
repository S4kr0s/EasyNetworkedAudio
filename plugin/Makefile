OUT = ../.build/mic
LIB = $(OUT)/libASPL
SHA = 47f688ed6bb637ab8b7f4b36864734b2b1f69b6b
SDK := $(shell xcrun --sdk macosx --show-sdk-path)
FLAGS = -I../app/Engine/include -isysroot "$(SDK)" -std=c++20 -O2 -fvisibility=hidden -mmacosx-version-min=15.0 -isystem $(LIB)/include -I$(LIB)/src
DRIVER = $(OUT)/EasyNetworkMic.driver/Contents
all: $(DRIVER)/MacOS/EasyNetworkMic
$(LIB)/.ready:
	mkdir -p $(LIB)
	curl -fsSL --retry 3 'https://codeload.github.com/gavv/libASPL/tar.gz/$(SHA)' -o $(OUT)/source.tgz
	echo '6ea01e80b4413881e47975b5bff3dba03deb8b841b077c222c7b54cdc5dcd5d2  $(OUT)/source.tgz' | shasum -a 256 -c -
	tar -xzf $(OUT)/source.tgz -C $(LIB) --strip-components=1
	touch $@
$(DRIVER)/MacOS/EasyNetworkMic: Device.cpp ../app/Engine/include/MicTransport.h Info.plist $(LIB)/.ready
	$(MAKE) objects
	mkdir -p $(DRIVER)/MacOS
	cp Info.plist $(DRIVER)/
	clang++ $(FLAGS) -Wall -bundle Device.cpp $(OUT)/*.o -framework CoreAudio -framework CoreFoundation -Wl,-exported_symbol,_NetworkMicFactory -o $(OUT)/binary
	mv $(OUT)/binary $@
objects: $(patsubst $(LIB)/src/%.cpp,$(OUT)/%.o,$(wildcard $(LIB)/src/*.cpp))
$(OUT)/%.o: $(LIB)/src/%.cpp
	clang++ $(FLAGS) -w -c $< -o $@
.PHONY: all objects test
test: all
	clang++ $(FLAGS) Test.cpp $(OUT)/*.o -framework CoreAudio -framework CoreFoundation -o $(OUT)/test
	$(OUT)/test
