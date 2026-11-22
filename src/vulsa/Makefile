VULSIMGEN ?= ../vultools/vulsimgen
VULLIB    ?= ../vultools/vullib

.PHONY: all run-sa4 run-sa8 run-sa16 clean

all: run-sa4 run-sa8 run-sa16

run-sa4:
	$(VULSIMGEN) -m MainSA4.cpp -l $(VULLIB) -o /tmp/vulsa_sa4 -f
	bash /tmp/vulsa_sa4/release.sh
	/tmp/vulsa_sa4/MainSA4_O3

run-sa8:
	$(VULSIMGEN) -m MainSA8.cpp -l $(VULLIB) -o /tmp/vulsa_sa8 -f
	bash /tmp/vulsa_sa8/release.sh
	/tmp/vulsa_sa8/MainSA8_O3

run-sa16:
	$(VULSIMGEN) -m MainSA16.cpp -l $(VULLIB) -o /tmp/vulsa_sa16 -f
	bash /tmp/vulsa_sa16/release.sh
	/tmp/vulsa_sa16/MainSA16_O3

clean:
	rm -rf /tmp/vulsa_sa4 /tmp/vulsa_sa8 /tmp/vulsa_sa16
