# PyMTL-native CoreMark speed test (counterpart of svsrc/coremark).
#
#   make run     run the speed test; COREMARK_BIN is required
#   make test    verification suite (synthetic completion + prefix check)
#
# `make -C pysrc/coremark` runs inside this directory, so use an absolute
# COREMARK_BIN there; `bash pysrc/coremark/run.sh` resolves caller-relative
# paths instead.
.PHONY: run test clean

run:
	python3 main.py

test:
	python3 test_coremark.py

clean:
	rm -rf __pycache__
