#!/bin/bash
# Runs NetSurf's test pages (ports/netsurf/tests) on the E-350 test disk in
# QEMU, one boot each, and prints each page's summary line (run_tests.sh
# PAGE:TAG... runs only those)
cd "$(dirname "$0")/../.."
N=Output/ports/netsurf
I="Output/test64-e350.img@@$((65536*512))"
E=$N/empty
: > $E
ALL="computed_style_test:CSTEST inline_style_test:IS geometry_test:GEO event_constructor_test:EV focus_test:FO children_test:CH insert_adjacent_test:IA serialize_test:SER template_raf_test:TR webidl_conversion_test:WIDL replace_children_test:RC intl_test:INTL custom_properties_test:CP selector_list_test:SL error_report_test:ER range_test:RG canvas_test:CV"
for t in ${@:-$ALL}; do
	page=${t%%:*} tag=${t##*:}
	mcopy -o -i "$I" ports/netsurf/tests/$page.html ::/share/netsurf/$page.html
	mcopy -o -i "$I" $E ::/ns.err
	SMP=2 SHARING=only WAIT=14 ARGS="\"-v\",\"file:///data/share/netsurf/$page.html\"" timeout 29 ports/netsurf/drive.sh >/dev/null 2>&1
	mcopy -o -i "$I" ::/ns.err $N/ns.err
	echo "$page: $({ grep -a "$tag [0-9]\|$tag true\|$tag false\|$tag [a-z]" $N/ns.err; grep -a "Uncaught" $N/ns.err; } | sed 's/.*console_log: //' | head -2 | tr '\n' ' ')"
done
