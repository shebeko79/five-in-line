#!/bin/sh
# usage: sh tools/build.sh <name>...   builds tools/<name>.cpp or tools/<name>.cu into build/<name>.exe
LIBRARY="src/dump.cpp src/pns.cpp src/pns_moves.cpp src/pns_expand.cpp src/pns_report.cpp src/emit.cpp src/gpu.cu"
for name in "$@"; do
	if [ -f "tools/$name.cu" ]; then
		source="tools/$name.cu"
	else
		source="tools/$name.cpp"
	fi
	case $name in
	verify) # shares no code with the solver
		sh nv.sh "${OUT:-build}/$name.exe" "$source" || exit 1
		;;
	*)
		sh nv.sh "${OUT:-build}/$name.exe" "$source" $LIBRARY || exit 1
		;;
	esac
done
