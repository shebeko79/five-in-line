// diag <dump> <minStones> <maxStones> <maxStates>: how visible are the winning moves of the old proof to our static / threat-based move evaluation.
// Diagnostics only: nothing from the dump is fed to the solver.
#include "diag_common.h"

int main(int argc, char **argv)
{
	return run_diagnostics(argc, argv, false);
}
