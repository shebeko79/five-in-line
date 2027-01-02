// Threat searches run in a pool of persistent search slots. A kernel call is a short slice: every GPU thread resumes the search
// saved in its slot, takes new jobs when it is done and saves the unfinished one again. Long searches thus never hold up short ones.
#include "gpu.h"
#include "vct.h"
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <cstring>
#define CUDA_CHECK(x)                                                                       \
	do                                                                                      \
	{                                                                                       \
		cudaError_t e_ = (x);                                                               \
		if (e_ != cudaSuccess)                                                              \
		{                                                                                   \
			fprintf(stderr, "CUDA %s:%d %s\n", __FILE__, __LINE__, cudaGetErrorString(e_)); \
			exit(1);                                                                        \
		}                                                                                   \
	} while (0)

static constexpr int BLOCK_THREADS = 128;
static constexpr int SLOTS_PER_SM = 1024;
static constexpr u32 MAX_JOBS = 1 << 17; // in one kernel call

// A ticket names the query of a job: lane and index in the batch of the lane
static constexpr int TICKET_LANE_SHIFT = 22;
static constexpr u32 TICKET_INDEX_MASK = (1u << TICKET_LANE_SHIFT) - 1;

// Counters shared by the threads of a kernel call
enum Counter
{
	COUNT_TAKEN, // jobs taken; may run past the number of jobs
	COUNT_DONE,	 // results written
	COUNTER_COUNT,
};

struct GpuJob
{
	u32 ticket;
	u32 pos;
	u32 limit;
	u16 s1;
	u16 s2;
	u16 hint;
	u8 c1;
	u8 c2;
	u8 side;
	u8 maxDepth;
};

struct GpuDone
{
	u32 ticket;
	VcfResult result;
};

struct Slot
{
	Vct search;
	u32 ticket;
	u32 limit;
	u32 busy;
};

// Buffers on the card
struct GpuMemory
{
	Slot *slots;
	GpuJob *jobs;
	GpuDone *done;
	u32 *counters;
	Board *positions; // LANE_POSITIONS for each lane
	u64 *table;
	u64 tableSize;

	GpuMemory(int threads, u32 tableLog);
	void clear_table() { CUDA_CHECK(cudaMemset(table, 0, tableSize * sizeof(u64))); }
};

GpuMemory::GpuMemory(int threads, u32 tableLog)
{
	CUDA_CHECK(cudaMalloc(&slots, threads * sizeof(Slot)));
	CUDA_CHECK(cudaMemset(slots, 0, threads * sizeof(Slot)));
	CUDA_CHECK(cudaMalloc(&jobs, MAX_JOBS * sizeof(GpuJob)));
	CUDA_CHECK(cudaMalloc(&done, (MAX_JOBS + threads) * sizeof(GpuDone)));
	CUDA_CHECK(cudaMalloc(&counters, COUNTER_COUNT * sizeof(u32)));
	CUDA_CHECK(cudaMalloc(&positions, (size_t)Gpu::LANES * Gpu::LANE_POSITIONS * sizeof(Board)));

	// The table is a power of two: the given one or the largest that fits into 60% of the free memory
	size_t freeBytes;
	size_t totalBytes;
	cudaMemGetInfo(&freeBytes, &totalBytes);
	tableSize = 1;
	if (tableLog)
		tableSize <<= tableLog;
	else
		while (tableSize * 2 * sizeof(u64) < freeBytes * 6 / 10)
			tableSize *= 2;
	CUDA_CHECK(cudaMalloc(&table, tableSize * sizeof(u64)));
	clear_table();
}

__global__ void slice_kernel(const Board *positions, const GpuJob *jobs, u32 jobCount, u32 *counters, GpuDone *done, Slot *slots, u32 steps, u64 *table, u64 mask)
{
	// Resume the search saved in the slot
	Slot &slot = slots[blockIdx.x * blockDim.x + threadIdx.x];
	Vct search;
	u32 ticket = 0;
	u32 limit = 0;
	bool busy = slot.busy != 0;
	if (busy)
	{
		search = slot.search;
		ticket = slot.ticket;
		limit = slot.limit;
	}

	for (u32 k = 0; k < steps; k++)
	{
		// Take a new job
		if (!busy)
		{
			if (counters[COUNT_TAKEN] >= jobCount)
				break;
			u32 index = atomicAdd(counters + COUNT_TAKEN, 1);
			if (index >= jobCount)
				break;
			const GpuJob &job = jobs[index];
			const Board &position = positions[job.pos];
			for (int y = 0; y < BOARD_SIZE; y++)
			{
				search.board.rows[COLOR_X][y] = position.rows[COLOR_X][y];
				search.board.rows[COLOR_O][y] = position.rows[COLOR_O][y];
			}
			if (job.s1 != NO_CELL)
				put(search.board, job.c1, job.s1);
			if (job.s2 != NO_CELL)
				put(search.board, job.c2, job.s2);
			search.init(job.side, job.maxDepth, job.hint);
			ticket = job.ticket;
			limit = job.limit;
			busy = true;
		}

		// One step of the search; write the result when it is finished
		Outcome ok = search.step(table, mask);
		if (ok == OUT_RUNNING && search.nodes >= limit)
			ok = OUT_LIMIT;
		if (ok != OUT_RUNNING)
		{
			GpuDone d;
			d.ticket = ticket;
			d.result.ok = ok;
			d.result.nodes = search.nodes;
			d.result.plies = 0;
			d.result.first = NO_CELL;
			if (ok == OUT_WIN)
			{
				d.result.plies = search.plies[0];
				d.result.first = first_win(search);
			}
			done[atomicAdd(counters + COUNT_DONE, 1)] = d;
			busy = false;
		}
	}

	// Save the unfinished search
	if (busy)
	{
		slot.search = search;
		slot.ticket = ticket;
		slot.limit = limit;
	}
	slot.busy = busy;
}

Gpu::Gpu(int slots)
{
	CUDA_CHECK(cudaSetDeviceFlags(cudaDeviceScheduleBlockingSync));
	cudaDeviceProp properties;
	CUDA_CHECK(cudaGetDeviceProperties(&properties, 0));
	threads = slots ? slots : properties.multiProcessorCount * SLOTS_PER_SM;
	threads = threads / BLOCK_THREADS * BLOCK_THREADS;
	fprintf(stderr, "GPU %s SMs=%d threads=%d\n", properties.name, properties.multiProcessorCount, threads);
}

Gpu::~Gpu()
{
	{
		std::lock_guard<std::mutex> lock(mutex);
		quit = true;
	}
	wakeUp.notify_all();
	if (serverThread.joinable())
		serverThread.join();
}

void Gpu::set_positions(const std::vector<Board> &positions, int lane)
{
	if (positions.size() > LANE_POSITIONS)
	{
		fprintf(stderr, "batch too large for a lane\n");
		exit(1);
	}
	std::lock_guard<std::mutex> lock(mutex);
	lanes[lane].positions = positions;
	lanes[lane].positionsChanged = true;
}

// Hands the queries over to the server thread and waits for all the results
void Gpu::vct(const std::vector<VcfQuery> &queries, std::vector<VcfResult> &results, u32 limit, int maxDepth, int laneIndex)
{
	results.resize(queries.size());
	if (queries.empty())
		return;
	std::unique_lock<std::mutex> lock(mutex);
	if (!serverThread.joinable())
		serverThread = std::thread([this]
								   { server(); });
	Lane &lane = lanes[laneIndex];
	lane.results = &results;
	lane.left = queries.size();
	lane.queries = &queries;
	lane.limit = limit;
	lane.maxDepth = maxDepth;
	lane.hasNewJobs = true;
	wakeUp.notify_all();
	lane.done.wait(lock, [&]
				   { return lane.left == 0; });
}

void Gpu::clear_table()
{
	std::lock_guard<std::mutex> lock(mutex);
	clearRequested = true;
}

bool Gpu::has_new_jobs() const
{
	for (const Lane &lane : lanes)
		if (lane.hasNewJobs)
			return true;
	return false;
}

// Turns the new queries of all the lanes into jobs and uploads the changed positions
void Gpu::collect_jobs(GpuMemory &memory, std::deque<GpuJob> &pending)
{
	for (int i = 0; i < LANES; i++)
	{
		Lane &lane = lanes[i];
		if (!lane.hasNewJobs)
			continue;
		lane.hasNewJobs = false;
		if (lane.positionsChanged)
		{
			CUDA_CHECK(cudaMemcpy(memory.positions + (size_t)i * LANE_POSITIONS, lane.positions.data(), lane.positions.size() * sizeof(Board), cudaMemcpyHostToDevice));
			lane.positionsChanged = false;
		}
		for (size_t k = 0; k < lane.queries->size(); k++)
		{
			const VcfQuery &query = (*lane.queries)[k];
			GpuJob job;
			job.ticket = (u32)i << TICKET_LANE_SHIFT | (u32)k;
			job.pos = i * LANE_POSITIONS + query.pos;
			job.limit = lane.limit;
			job.s1 = query.s1;
			job.s2 = query.s2;
			job.c1 = query.c1;
			job.c2 = query.c2;
			job.hint = query.hint == NO_HINT ? NO_CELL : (u16)query.hint;
			job.side = query.side;
			job.maxDepth = (u8)lane.maxDepth;
			pending.push_back(job);
		}
	}
}

// The only thread that talks to the card: runs slices while there are jobs or unfinished searches
void Gpu::server()
{
	CUDA_CHECK(cudaSetDevice(0));
	GpuMemory memory(threads, tableLog);
	std::deque<GpuJob> pending;
	std::vector<GpuJob> upload;
	std::vector<GpuDone> finished;
	size_t live = 0; // jobs inside slots
	std::unique_lock<std::mutex> lock(mutex);
	for (;;)
	{
		// Wait for work
		wakeUp.wait(lock, [&]
					{ return quit || live || !pending.empty() || has_new_jobs(); });
		if (quit)
			break;
		if (clearRequested)
		{
			memory.clear_table();
			clearRequested = false;
		}
		collect_jobs(memory, pending);
		lock.unlock();

		// Upload the jobs and run one slice
		auto startTime = std::chrono::steady_clock::now();
		size_t jobCount = pending.size() < MAX_JOBS ? pending.size() : MAX_JOBS;
		upload.assign(pending.begin(), pending.begin() + jobCount);
		if (jobCount)
			CUDA_CHECK(cudaMemcpy(memory.jobs, upload.data(), jobCount * sizeof(GpuJob), cudaMemcpyHostToDevice));
		CUDA_CHECK(cudaMemset(memory.counters, 0, COUNTER_COUNT * sizeof(u32)));
		slice_kernel<<<threads / BLOCK_THREADS, BLOCK_THREADS>>>(memory.positions, memory.jobs, (u32)jobCount, memory.counters, memory.done, memory.slots, sliceSteps, memory.table, memory.tableSize - 1);
		CUDA_CHECK(cudaGetLastError());

		// Download the results
		u32 counters[COUNTER_COUNT];
		CUDA_CHECK(cudaMemcpy(counters, memory.counters, sizeof(counters), cudaMemcpyDeviceToHost));
		size_t taken = counters[COUNT_TAKEN] < jobCount ? counters[COUNT_TAKEN] : jobCount;
		u32 doneCount = counters[COUNT_DONE];
		pending.erase(pending.begin(), pending.begin() + taken);
		finished.resize(doneCount);
		if (doneCount)
			CUDA_CHECK(cudaMemcpy(finished.data(), memory.done, doneCount * sizeof(GpuDone), cudaMemcpyDeviceToHost));
		live += taken;
		live -= doneCount;

		// Hand the results out to the lanes
		lock.lock();
		seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - startTime).count();
		slices++;
		busySum += live;
		for (const GpuDone &d : finished)
		{
			Lane &lane = lanes[d.ticket >> TICKET_LANE_SHIFT];
			(*lane.results)[d.ticket & TICKET_INDEX_MASK] = d.result;
			nodes += d.result.nodes;
			queries++;
			if (--lane.left == 0)
				lane.done.notify_all();
		}
	}
}
