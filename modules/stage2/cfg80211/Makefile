obj-m += cfg80211.o
cfg80211-y := core.o sysfs.o radiotap.o util.o reg.o scan.o nl80211.o \
              mlme.o ibss.o sme.o chan.o ethtool.o mesh.o ap.o trace.o \
              ocb.o pmsr.o of.o shipped-certs.o rfkill_compat.o
CFLAGS_trace.o := -I$(src)
ccflags-y += -DCONFIG_CFG80211=1
ccflags-y += -DCONFIG_CFG80211_USE_KERNEL_REGDB_KEYS=1
ccflags-y += -DCONFIG_CFG80211_REQUIRE_SIGNED_REGDB=1
ccflags-y += -DCONFIG_CFG80211_DEFAULT_PS=1
ccflags-y += -DCONFIG_CFG80211_CRDA_SUPPORT=1
ccflags-y += -DCONFIG_OF=1 -Wno-unused-function
