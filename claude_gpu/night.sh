# Finishes the proof: solves what is left of the reply (1,0), joins the eight proofs and checks the result.
# Can be stopped (Ctrl+C) and started again at any time: at most the current half hour is lost. Log: build/night.log
cd "$(dirname "$0")" || exit 1

# Settings, can be given in the environment
SOLVER=${SOLVER:-./build/solver_k.exe}
VERIFY=${VERIFY:-./build/verify_p.exe}
O=${O:-build/open8}	# results of the solver
T=${T:-1800}		# seconds for one run
LOG=${LOG:-build/night.log}
OUT=${OUT:-f5_gpu_complete.txt}
A="-pw build/rank/all5.bin -pk 8 -l2 15000 -l3 60000 -la 32"

say() {
	echo "$(date '+%d.%m %H:%M') $*" | tee -a $LOG
}

# Dumps of everything solved so far
files() {
	cat build/open7/files
	ls $O/*.txt
}

# ... as options of the solver
db() {
	for f in $(files); do
		printf ' -db %s' $f
	done
}

# run <name> <key> <seconds>: solved proof -> $O/<name>.txt, otherwise the solved part -> $O/<name>.p<n>.txt
run() {
	n=1
	while [ -e $O/$1.p$n.txt ] || [ -e $O/$1.$n.log ]; do
		n=$((n+1))
	done
	rm -f $O/tmp.part $O/tmp.full
	$SOLVER $A $(db) -t $3 -tr 1 -pn 9 -po $O/tmp.part -o $O/tmp.full $2 > $O/$1.$n.log 2>&1
	if [ -f $O/tmp.full ]; then
		mv $O/tmp.full $O/$1.txt
		say "$1: SOLVED"
	else
		[ -f $O/tmp.part ] && mv $O/tmp.part $O/$1.p$n.txt
		say "$1: not yet, run $n, $(grep '^t=' $O/$1.$n.log | tail -1 | cut -d' ' -f1-3)"
	fi
}

say "started"

# A and B are solved, so C finishes the second move (-1,-1); D is solved, so E finishes the second move (-1,1): either is enough
r=0
while [ ! -f $O/C.txt ] && [ ! -f $O/E.txt ]; do
	r=$((r+1))
	[ $r -gt 20 ] && {
		say "stopped after 20 rounds"
		exit 1
	}
	run C 010101000001010202020202 $T
	[ -f $O/C.txt ] || run E 010001000101010102000002 $T
done

# The whole reply (1,0)
[ -f $O/000001000102.txt ] || run 000001000102 000001000102 2400
[ -f $O/000001000102.txt ] || {
	say "the whole reply (1,0) did not close, look at $O/000001000102.*.log"
	exit 1
}

# One dump with the states the proof uses
say "joining the proofs"
sh tools/merge.sh build/full_all.txt $(files) && REACHED=build/full.txt COUNT_ONLY=1 $VERIFY build/full_all.txt 000001 > build/full_count.log 2>&1
tail -1 build/full_count.log | tee -a $LOG

# The check of the result
say "checking every leaf, about an hour"
$VERIFY build/full.txt 000001 > build/full_check.log 2>&1
res=$?
tail -1 build/full_check.log | tee -a $LOG
if [ $res = 0 ]; then
	cp build/full.txt $OUT
	say "DONE: $OUT"
else
	say "the check found problems, see build/full_check.log"
fi
