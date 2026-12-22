SHELL := /bin/bash

# this is for openbench
ifdef EXE
   export FORCEDNAME=$(EXE)
endif

ifdef EVALFILE
   export EMBEDDEDNNUEPATH=$(EVALFILE)
   export SKIPMD5CHECK=1
else
   export EMBEDDEDNNUENAME=nihilist_nugget.bin
endif

.PHONY: config fathom build dist release clean

.DEFAULT_GOAL:= build 

ROOT_DIR:=$(shell dirname $(realpath $(firstword $(MAKEFILE_LIST))))

config:
	@echo "-----------------------------------------------------"
	@echo "Looking for the good net..."
	@chmod +x $(ROOT_DIR)/Tools/build/*.sh
	@mkdir -p Tourney
	@if [ ! -e $(ROOT_DIR)/Tourney/nn.bin ]; then \
	   echo "No net, downloading..." \
	   && curl -skL https://github.com/tryingsomestuff/NNUE-Nets/raw/master/$${EMBEDDEDNNUENAME} > Tourney/nn.bin; \
	fi
	@NETMD5=$$(md5sum $(ROOT_DIR)/Tourney/nn.bin | awk '{print $$1}') \
	&& echo "Net md5: $${NETMD5}" \
	&& if [ "$${SKIPMD5CHECK}" != "1" ] && [ "$${NETMD5}" != "7f72f8f439ae62d1a9503044043607ab" ]; then \
	   echo "Bad net (md5: $${NETMD5}), downloading..." \
	   && curl -skL https://github.com/tryingsomestuff/NNUE-Nets/raw/master/$${EMBEDDEDNNUENAME} > Tourney/nn.bin; \
	fi

fathom: config
	@echo "-----------------------------------------------------"
	@echo "Looking for Fathom lib"
	@git rev-parse --is-inside-work-tree > /dev/null 2>&1 \
	    && git submodule update --init -- Fathom > /dev/null 2>&1 || (rm -rf Fathom && git clone https://github.com/jdart1/Fathom.git)

release: config fathom
	@$(ROOT_DIR)/Tools/build/release.sh

build: config fathom
	@$(ROOT_DIR)/Tools/build/build.sh

android: config fathom
	@$(ROOT_DIR)/Tools/build/buildAndroid.sh

# MPI=1 builds and copies the distributed engine (minic_dev_linux_x64_mpi)
DIST_EXE := minic_dev_linux_x64$(if $(filter 1,$(MPI)),_mpi)

dist: build
	@mkdir -p Tourney
	@cp Dist/Minic3/$(DIST_EXE) Tourney/

# objects of every build configuration (see minic_build in Tools/build/common)
clean:
	@rm -rf $(ROOT_DIR)/.build

