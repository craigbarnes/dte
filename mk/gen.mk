GEN_MK = $(lastword $(MAKEFILE_LIST))
CURL = curl
FETCH = $(CURL) -LSs -o '$@'
LUA = lua
STRIPNL = sed '$${/^$$/d}'

UCD_FILES = $(addprefix .cache/, \
    UnicodeData.txt EastAsianWidth.txt DerivedCoreProperties.txt )

gen-unidata: $(UCD_FILES)
	$(E) GEN src/util/unidata.h
	$(Q) $(LUA) src/util/unidata.lua $(UCD_FILES) | $(STRIPNL) > src/util/unidata.h

$(UCD_FILES): $(GEN_MK) | .cache/
	$(E) FETCH $@
	@# TODO: See `git grep -Ei 'unicode.*18'` when bumping the Unicode version
	$(Q) $(FETCH) https://unicode.org/Public/18.0.0/ucd/$(@F)

.cache/:
	@mkdir -p $@


.PHONY: gen-unidata
