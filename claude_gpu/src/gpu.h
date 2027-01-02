// Batched threat searches on the GPU.
#pragma once
#include "vcf.h"
#include <vector>
#include <deque>
#include <mutex>
#include <condition_variable>
#include <thread>

struct GpuJob;
struct GpuMemory;

struct Gpu
{
	static constexpr int LANES = 512;
	static constexpr int LANE_POSITIONS = 1024;

	// slots: number of searches that run at the same time, 0 = 1024 per SM
	Gpu(int slots = 0);
	~Gpu();

	// Each lane is one host thread with its own positions; lanes may call vct at the same time and share the pool of GPU threads.
	void set_positions(const std::vector<Board> &positions, int lane = 0);
	void vct(const std::vector<VcfQuery> &queries, std::vector<VcfResult> &results, u32 limit, int maxDepth, int lane = 0);
	void clear_table(); // takes effect before the next slice

	// Statistics
	double seconds = 0;
	u64 nodes = 0;
	u64 queries = 0;
	u64 slices = 0;
	u64 busySum = 0; // unfinished searches, summed over the slices

	// Settings
	u32 sliceSteps = 128;
	u32 tableLog = 0; // log2 of the table size, 0 = by the free memory
	int threads;

private:
	struct Lane
	{
		std::vector<Board> positions;
		bool positionsChanged = false;
		bool hasNewJobs = false;
		const std::vector<VcfQuery> *queries = nullptr;
		std::vector<VcfResult> *results = nullptr;
		size_t left = 0; // queries without a result
		u32 limit = 0;
		int maxDepth = 0;
		std::condition_variable done;
	};

	Lane lanes[LANES];
	std::mutex mutex;
	std::condition_variable wakeUp;
	std::thread serverThread;
	bool quit = false;
	bool clearRequested = false;

	void server();
	bool has_new_jobs() const;
	void collect_jobs(GpuMemory &memory, std::deque<GpuJob> &pending);
};
