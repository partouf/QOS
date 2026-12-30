# qos_optional_modules(PROGRAM NAME...): modules PROGRAM calls when they are
# there: it also starts without them (qos/runtime/records.h, has_module). It
# has to declare what it calls [[gnu::weak]]; --as-needed would drop a
# library with only weak uses, and the calls would go to address 0.
function(qos_optional_modules program)
	target_link_libraries(${program} PRIVATE modules "-Wl,--push-state,--no-as-needed")
	foreach(name ${ARGN})
		target_link_libraries(${program} PRIVATE "-l${name}")
	endforeach()
	target_link_libraries(${program} PRIVATE "-Wl,--pop-state")
endfunction()
