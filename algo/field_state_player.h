#ifndef field_state_playerH
#define field_state_playerH
#include "game.h"
#include "field_state.h"

namespace Gomoku { namespace State5
{
	class node_t;

	extern unsigned common_deep;
	extern unsigned gl_threat_deep;
	extern bool full_field_mode;
	
	constexpr size_t thread_deep_max_nodes = 60000000;

	struct Ctx
	{
		enum Flag {fl_regular,fl_all_at_once,fl_process_low};

		unsigned threat_deep;
		size_t max_nodes;
		Step prove_color;
		Flag flag;
		
		Ctx(unsigned _threat_deep, size_t _max_nodes, Step _prove_color, Flag _flag = fl_regular) :
			threat_deep(_threat_deep), max_nodes(_max_nodes), prove_color(_prove_color), flag(_flag)
		{
		}
	};

	struct node_res_t
	{
		enum Outcome {neutral, win, fail};
		Outcome outcome = neutral;
		hash_t crc = 0;
		union
		{
			int i = 0;
			unsigned n;
		};
	};


	class field_state_player_t : public iplayer_t
	{
		friend class node_t;
	public:
		field_state_player_t();
		void delegate_step() override;
        bool is_thinking() const override{return thinking>0;}
		node_t solve();
		inline void set_ctxs(const std::vector<Ctx>& _ctxs) {ctxs=_ctxs;}

        POLIMVAR_IMPLEMENT_CLONE(field_state_player_t )

	private:
		field_t field;
		field5_t field5;
		std::vector<Ctx> ctxs;
		std::unordered_map<hash_t, node_res_t> hashed;

        int thinking = 0;

		static std::vector<Ctx> create_ctxs();
	};

	class fork_t
	{
	public:
		fork_t() = default;
		fork_t(const point& p) : active(true),count(1)
		{
			pts[0] = p;
		}

		inline void add(const point& p)
		{
			if(std::find(pts,pts+count,p) != pts+count)
				return;
			
			if (count == 3)
			{
				out_of_bound = true;
				return;
			}

			pts[count]=p;
			++count;
			return;
		}

		inline void limit_to_move_point_only()
		{
			count = 1;
		}


		void merge(const fork_t& other)
		{
			if (!active)
			{
				*this = other;
				return;
			}
			
			active = other.active;
			count = std::remove_if(pts, pts + count, [&other](const point& p)
				{
					return std::find(other.pts,other.pts+other.count,p) == other.pts+other.count;
				}) - pts;
		}

		inline bool is_active() const {return active;}
		inline bool is_empty_set() const {return active && count==0;}
		inline bool inside(const point& p) const {return !active || std::find(pts,pts+count,p) != pts+count;}
		inline bool	is_out_of_bound() const {return out_of_bound;}
		inline bool	is_complete() const {return count == 3;}
	private:
		bool active = false;
		unsigned count = 0;
		bool out_of_bound = false;
		point pts[3];
	};


	class node_t
	{
	public:
		const step_t prev_step;
		const unsigned deep;
		unsigned threat_deep;
		const Step move_color;

		node_t(field_state_player_t& _player, const step_t& st, unsigned _deep, unsigned _threat_deep);

		void process();
		void process_lookup(Ctx _ctx);

		point get_next_step() const;

		void log_statistic() const;
		void reset_ctx(const Ctx& c);

		inline bool is_complete() const {return !wins.empty() || neutrals.empty();}
		inline bool fails_exists() const {return !fails.empty() || forced_max_fail != 0 ;}
		const npoint* get_min_win() const;
		const npoint* get_max_fail() const;
		int best_neutral_score() const;

		void replace_shorter_wins(const node_t& rnode);
		void replace_shorter_fails(const node_t& rnode);

		inline const ipoints_t& get_neutrals() const {return neutrals;}
		inline const npoints_t& get_wins() const {return wins;}
		inline const npoints_t& get_fails() const {return fails;}

		static size_t nodes_created;
		static Ctx ctx;
	private:
		field_state_player_t& player;

		ipoints_t neutrals; 
		npoints_t wins;
		npoints_t fails;
		
		bool deep_limit_reached = false;
		bool expect_all_fails = false;
		unsigned forced_max_fail = 0;

		fork_t oposite_fork;

		void process(points_t& pts);

		bool mark_unchecked_make_move(const points_range& rng);
		bool make_move_find_win(const points_range& rng);
		void make_move(const point& p);
		node_res_t calc_move(const step_t& new_step);

		void limit_to_p4_fork(const points_t& other_p4h);
		void process_oposite_forked(points_range& rng);
		void reset_intermediate_state();

		points_t::const_iterator find_p4_fork_that_really_wins(const points_range& rng);
	};


} }//namespace Gomoku

#endif

