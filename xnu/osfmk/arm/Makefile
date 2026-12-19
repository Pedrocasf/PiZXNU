export MakeInc_cmd=${SRCROOT}/makedefs/MakeInc.cmd
export MakeInc_def=${SRCROOT}/makedefs/MakeInc.def
export MakeInc_rule=${SRCROOT}/makedefs/MakeInc.rule
export MakeInc_dir=${SRCROOT}/makedefs/MakeInc.dir


include $(MakeInc_cmd)
include $(MakeInc_def)

# Grows as osfmk/arm gains the machine-dependent headers MI code includes
# through <machine/...> (cpu_data.h, pmap.h, locks.h, ...).
EXPORT_ONLY_FILES = \
		    arch.h \
		    asm.h \
		    ast.h \
		    ast_types.h \
		    cpu_affinity.h \
		    cpu_capabilities.h \
		    cpu_data.h \
		    cpu_number.h \
		    early_io.h \
		    hw_lock_types.h \
		    io_map_entries.h \
		    lock.h \
		    locks.h \
		    machine_routines.h \
		    pmap.h \
		    simple_lock.h \
		    thread.h

INSTALL_MD_DIR = arm

INSTALL_MD_LIST =

INSTALL_MD_LCL_LIST = cpu_capabilities.h

INSTALL_KF_MD_LIST = arch.h asm.h

INSTALL_KF_MD_LCL_LIST = $(filter-out cpu_data.h, $(EXPORT_ONLY_FILES))

EXPORT_MD_LIST = ${EXPORT_ONLY_FILES}

EXPORT_MD_DIR = arm

include $(MakeInc_rule)
include $(MakeInc_dir)


