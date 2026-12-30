# SPDX-License-Identifier: LGPL-2.1-or-later
# KRAMPUS (MIT): krampus.cpp includes its asm.hpp and prove.hpp. KRAMPUS names
# a checkout: ../krampus if that is one, else build/krampus, which is cloned
# at the commit that krampus.cpp was written for.
KRAMPUS_REV = 38c6468a95cf2c60abac8f66fee037e0347cbd51
KRAMPUS ?= $(if $(wildcard ../krampus/prove.hpp),../krampus,build/krampus)
PLUGIN_FLAGS_krampus = -I$(KRAMPUS)
PLUGIN_DEPS_krampus = $(KRAMPUS)/prove.hpp $(KRAMPUS)/asm.hpp

build/krampus/prove.hpp:
	mkdir -p build
	git clone -q https://github.com/chadbrewbaker/krampus build/krampus
	git -C build/krampus -c advice.detachedHead=false checkout -q $(KRAMPUS_REV)
# The clone brings the other header too.
build/krampus/asm.hpp: build/krampus/prove.hpp ;
