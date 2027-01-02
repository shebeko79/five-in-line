// diag2 <dump> <minStones> <maxStones> <maxStates>: the same as diag, and how many replies to the winning move stay open at growing node limits
#include "diag_common.h"

int main(int argc, char **argv)
{
	return run_diagnostics(argc, argv, true);
}
