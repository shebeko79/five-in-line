# merge.sh <out> <dump>...   joins the proofs of the eight replies into one dump rooted at 000001
out=$1
shift
export LC_ALL=C

# Every key once, positions with more stones first
awk -F';' '
	{ sub(/\r$/, "") }
	!($1 in seen) {
		seen[$1] = 1
		printf "%04d;%s\n", length($1), $0
	}' "$@" | sort -t';' -k1,1nr -s | cut -d';' -f2- > $out

# The root: one stone and all the replies within four cells on its lines
awk '
	BEGIN {
		for (k = 4; k >= 1; k--)
			for (x = -1; x <= 1; x++)
				for (y = -1; y <= 1; y++)
					if (x || y)
						replies = replies sprintf("%02x%02xe8030000", (x * k + 256) % 256, (y * k + 256) % 256)
		print "000001;" replies ";;"
	}' >> $out
