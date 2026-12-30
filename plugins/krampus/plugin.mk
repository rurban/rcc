# SPDX-License-Identifier: LGPL-2.1-or-later
# KRAMPUS (MIT): krampus.cpp includes its asm.hpp and prove.hpp, which are
# here in krampus/, at the commit that krampus/COMMIT names, with the calling
# convention of Windows (KRAMPUS pull request 2) on top. update.sh takes them
# from another commit, and KRAMPUS=dir builds with those of a checkout.
KRAMPUS ?= plugins/krampus/krampus
PLUGIN_FLAGS_krampus = -I$(KRAMPUS)
PLUGIN_DEPS_krampus = $(KRAMPUS)/prove.hpp $(KRAMPUS)/asm.hpp $(KRAMPUS)/rules.inc $(KRAMPUS)/syscalls.inc
