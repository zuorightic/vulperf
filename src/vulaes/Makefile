VULSIMGEN ?= ../vultools/vulsimgen
VULLIB    ?= ../vultools/vullib

.PHONY: all run-aes1 run-aes2 clean

all: run-aes1 run-aes2

run-aes1:
	$(VULSIMGEN) -m MainAes1.cpp -l $(VULLIB) -o /tmp/vulaes_aes1 -f
	bash /tmp/vulaes_aes1/release.sh
	/tmp/vulaes_aes1/MainAes1_O3

run-aes2:
	$(VULSIMGEN) -m MainAes2.cpp -l $(VULLIB) -o /tmp/vulaes_aes2 -f
	bash /tmp/vulaes_aes2/release.sh
	/tmp/vulaes_aes2/MainAes2_O3

clean:
	rm -rf /tmp/vulaes_aes1 /tmp/vulaes_aes2
