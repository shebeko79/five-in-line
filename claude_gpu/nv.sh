#!/bin/sh
# usage: ./nv.sh out.exe files...   (Windows build through nvcc + MSVC 14.29)
out=$1; shift
MSYS_NO_PATHCONV=1 cmd /c ".\\build.bat nvcc -O3 -std=c++17 -Xcompiler /EHsc -Xcompiler /O2 -Xcompiler /openmp -o $out $*"
