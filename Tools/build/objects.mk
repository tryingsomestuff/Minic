# Parallel and incremental compilation of Minic, driven by minic_build() in Tools/build/common.
# Every source becomes one object (with its header dependencies), then all objects are linked.
#
# Inputs come from the environment:
#   MINIC_SRC       sources, relative to the repository root (the working directory)
#   MINIC_OBJDIR    object directory, one per compiler/flags combination
#   MINIC_OUT       linked output
#   MINIC_CXX       compiler
#   MINIC_CXXFLAGS  flags used to compile every source and to link
#   MINIC_LDFLAGS   link-only arguments (objects, libraries, linker options)
#   MINIC_LTOFLAGS  link-only LTO parallelism flag, may be empty
#   MINIC_PCH       header to precompile and force-include, may be empty
#   MINIC_PCH_EXT   precompiled header extension expected by the compiler (gch or pch)
#   MINIC_NET       embedded network file, may be empty
#   MINIC_VERBOSE   1 to print full command lines
#
# Recipes expand the flags as $$VAR in the shell, without quote removal, which is how the
# build scripts expanded their unquoted $OPT before.

.SUFFIXES:
.DELETE_ON_ERROR:

OBJ := $(patsubst %.cpp,$(MINIC_OBJDIR)/%.o,$(MINIC_SRC))

ifeq ($(MINIC_VERBOSE),1)
Q :=
else
Q := @
endif

ifneq ($(MINIC_PCH),)
PCH_HEADER := $(MINIC_OBJDIR)/pch/$(notdir $(MINIC_PCH))
PCH_OUT    := $(PCH_HEADER).$(MINIC_PCH_EXT)
PCH_FLAGS  := -Winvalid-pch -include $(PCH_HEADER)
endif

$(MINIC_OUT): $(OBJ)
	@echo "  LINK  $(notdir $@)"
	@mkdir -p $(@D)
	$(Q)$$MINIC_CXX $$MINIC_CXXFLAGS $$MINIC_LTOFLAGS $(OBJ) $$MINIC_LDFLAGS -o $@

$(MINIC_OBJDIR)/%.o: %.cpp $(PCH_OUT)
	@echo "  CXX   $<"
	@mkdir -p $(@D)
	$(Q)$$MINIC_CXX $$MINIC_CXXFLAGS $(PCH_FLAGS) -MMD -MP -c $< -o $@

ifneq ($(MINIC_PCH),)
$(PCH_OUT): $(MINIC_PCH)
	@echo "  PCH   $<"
	@mkdir -p $(@D)
	$(Q)cp $< $(PCH_HEADER)
	$(Q)$$MINIC_CXX $$MINIC_CXXFLAGS -x c++-header -MMD -MP -MF $@.d -MT $@ -c $(PCH_HEADER) -o $@
endif

# The network is embedded by an assembler directive (incbin), invisible to -MMD.
ifneq ($(MINIC_NET),)
$(MINIC_OBJDIR)/Source/nnue/nnueImpl.o: $(MINIC_NET)
endif

-include $(OBJ:.o=.d) $(if $(PCH_OUT),$(PCH_OUT).d)
