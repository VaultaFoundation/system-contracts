#include <boost/test/unit_test.hpp>
#include <eosio/chain/config.hpp>

#include <set>

#include "eosio.system_tester.hpp"

using namespace eosio_system;

namespace {

struct missed_rounds_tester : eosio_system_tester {
   std::vector<name> producers;

   explicit missed_rounds_tester( uint32_t num_producers = 21, setup_policy policy = setup_policy::full )
   : eosio_system_tester( setup_level::full, policy ) {
      producers = active_and_vote_producers( num_producers );
      produce_blocks_for_n_rounds( 2 );
   }

   uint32_t head_slot() const { return head().timestamp().slot; }

   uint32_t round_slots() const { return control->active_producers().producers.size() * config::producer_repetitions; }

   name scheduled_producer( uint32_t slot ) const {
      const auto& schedule = control->active_producers().producers;
      return schedule[(slot / config::producer_repetitions) % schedule.size()].producer_name;
   }

   // Produces the next block `slots` slots after the head block.
   void produce_block_at( uint32_t slots ) {
      produce_block( fc::milliseconds( config::block_interval_ms * slots ) );
   }

   // Produces blocks until the next slot starts `prod`'s turn.
   void produce_until_turn_of( name prod ) {
      for( uint32_t i = 0; head().producer() == prod || scheduled_producer( head_slot() + 1 ) != prod; ++i ) {
         BOOST_REQUIRE( i < 2 * round_slots() );
         produce_block();
      }
   }

   // `prod` makes no block in its next turn.
   void skip_turn( name prod ) {
      produce_until_turn_of( prod );
      produce_block_at( config::producer_repetitions + 1 );
      BOOST_REQUIRE( scheduled_producer( head_slot() ) != prod );
   }

   // `prod` makes only the last block of its next turn.
   void produce_late_in_turn( name prod ) {
      produce_until_turn_of( prod );
      produce_block_at( config::producer_repetitions );
      BOOST_REQUIRE_EQUAL( prod, head().producer() );
   }

   // Produces blocks until `prod` has made one.
   void produce_turn( name prod ) {
      for( uint32_t i = 0; head().producer() != prod; ++i ) {
         BOOST_REQUIRE( i < 2 * round_slots() );
         produce_block();
      }
   }

   // Produces blocks for `rounds` rounds, with no block in the turns of the `offline` producers.
   void produce_rounds_without( const std::set<name>& offline, uint32_t rounds ) {
      const uint32_t end = head_slot() + rounds * round_slots();
      while( head_slot() < end ) {
         uint32_t next = head_slot() + 1;
         while( offline.count( scheduled_producer( next ) ) )
            next = (next / config::producer_repetitions + 1) * config::producer_repetitions; // first slot of the next turn
         produce_block_at( next - head_slot() );
      }
   }

   uint32_t missed_rounds( name prod ) {
      const std::vector<char> data = get_row_by_account( config::system_account_name, config::system_account_name, "missedrounds"_n, prod );
      if( data.empty() )
         return 0;
      return abi_ser.binary_to_variant( "missed_rounds_info", data, abi_serializer::create_yield_function(abi_serializer_max_time) )["missed_rounds"].as<uint32_t>();
   }

   bool is_active( name prod ) {
      return get_producer_info( prod )["is_active"].as<bool>();
   }

   bool in_schedule( name prod ) const {
      for( const auto& p : control->active_producers().producers )
         if( p.producer_name == prod )
            return true;
      return false;
   }

   void require_all_active() {
      for( const auto& p : producers )
         BOOST_REQUIRE( is_active( p ) );
   }
};

} // namespace

BOOST_AUTO_TEST_SUITE(eosio_system_missed_rounds_tests)

BOOST_FIXTURE_TEST_CASE( deactivated_after_three_missed_rounds, missed_rounds_tester ) try {
   const name prod = "defproducerc"_n;

   skip_turn( prod );
   BOOST_REQUIRE_EQUAL( 1u, missed_rounds( prod ) );
   BOOST_REQUIRE( is_active( prod ) );

   skip_turn( prod );
   BOOST_REQUIRE_EQUAL( 2u, missed_rounds( prod ) );
   BOOST_REQUIRE( is_active( prod ) );

   skip_turn( prod );
   BOOST_REQUIRE_EQUAL( 3u, missed_rounds( prod ) );
   BOOST_REQUIRE( !is_active( prod ) );

   // a deactivated producer can no longer claim rewards, as with rmvproducer
   BOOST_REQUIRE_EQUAL( wasm_assert_msg( "producer does not have an active key" ),
                        push_action( prod, "claimrewards"_n, mvo()("owner", prod) ) );

   // nobody else was charged
   for( const auto& p : producers ) {
      if( p == prod )
         continue;
      BOOST_REQUIRE( is_active( p ) );
      BOOST_REQUIRE_EQUAL( 0u, missed_rounds( p ) );
   }
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( making_a_block_resets_missed_rounds, missed_rounds_tester ) try {
   const name prod = "defproducerk"_n;

   skip_turn( prod );
   skip_turn( prod );
   BOOST_REQUIRE_EQUAL( 2u, missed_rounds( prod ) );

   produce_turn( prod );
   BOOST_REQUIRE_EQUAL( 0u, missed_rounds( prod ) );

   skip_turn( prod );
   skip_turn( prod );
   BOOST_REQUIRE_EQUAL( 2u, missed_rounds( prod ) );
   BOOST_REQUIRE( is_active( prod ) );
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( one_block_in_a_turn_is_not_a_miss, missed_rounds_tester ) try {
   const name prod = "defproducerk"_n;

   for( int i = 0; i < 4; ++i )
      produce_late_in_turn( prod );

   BOOST_REQUIRE_EQUAL( 0u, missed_rounds( prod ) );
   BOOST_REQUIRE( is_active( prod ) );
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( unregistering_does_not_reset_missed_rounds, missed_rounds_tester ) try {
   const name prod = "defproducerk"_n;

   skip_turn( prod );
   skip_turn( prod );
   BOOST_REQUIRE_EQUAL( 2u, missed_rounds( prod ) );

   // unregistered for its turn: the miss still counts
   BOOST_REQUIRE_EQUAL( success(), push_action( prod, "unregprod"_n, mvo()("producer", prod) ) );
   produce_block();
   skip_turn( prod );
   BOOST_REQUIRE_EQUAL( 3u, missed_rounds( prod ) );

   // registered again after it: deactivated at its next miss
   BOOST_REQUIRE_EQUAL( success(), regproducer( prod ) );
   BOOST_REQUIRE( is_active( prod ) );
   skip_turn( prod );
   BOOST_REQUIRE_EQUAL( 4u, missed_rounds( prod ) );
   BOOST_REQUIRE( !is_active( prod ) );
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( regproducer_after_deactivation, missed_rounds_tester ) try {
   const name prod = "defproducerf"_n;

   skip_turn( prod );
   skip_turn( prod );
   skip_turn( prod );
   BOOST_REQUIRE( !is_active( prod ) );

   // with no standby producer the schedule keeps its size, so `prod` stays in it and its misses go on counting
   skip_turn( prod );
   BOOST_REQUIRE_EQUAL( 4u, missed_rounds( prod ) );
   BOOST_REQUIRE( in_schedule( prod ) );

   // registering again while still not producing: deactivated again at the next miss
   BOOST_REQUIRE_EQUAL( success(), regproducer( prod ) );
   BOOST_REQUIRE( is_active( prod ) );
   skip_turn( prod );
   BOOST_REQUIRE( !is_active( prod ) );

   // registering again and producing clears the missed rounds
   BOOST_REQUIRE_EQUAL( success(), regproducer( prod ) );
   produce_turn( prod );
   BOOST_REQUIRE_EQUAL( 0u, missed_rounds( prod ) );
   skip_turn( prod );
   skip_turn( prod );
   BOOST_REQUIRE_EQUAL( 2u, missed_rounds( prod ) );
   BOOST_REQUIRE( is_active( prod ) );
} FC_LOG_AND_RETHROW()

BOOST_AUTO_TEST_CASE( standby_replaces_deactivated_producer ) try {
   missed_rounds_tester t( 22 );
   const name prod    = "defproducerc"_n;
   const name standby = "defproducerv"_n;
   BOOST_REQUIRE( t.in_schedule( prod ) );
   BOOST_REQUIRE( !t.in_schedule( standby ) );

   t.skip_turn( prod );
   t.skip_turn( prod );
   t.skip_turn( prod );
   BOOST_REQUIRE( !t.is_active( prod ) );

   // the new schedule is proposed in the same block, and is active within two rounds
   BOOST_REQUIRE( t.head().timestamp() == t.get_global_state()["last_producer_schedule_update"].as<block_timestamp_type>() );
   t.produce_blocks( 2 * t.round_slots() );
   BOOST_REQUIRE( !t.in_schedule( prod ) );
   BOOST_REQUIRE( t.in_schedule( standby ) );
   BOOST_REQUIRE_EQUAL( 21u, t.control->active_producers().producers.size() );
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( chain_halt_charges_nobody, missed_rounds_tester ) try {
   for( int i = 0; i < 4; ++i ) {
      produce_block( fc::minutes(2) );
      produce_blocks( 3 );
   }
   produce_block( fc::hours(1) );
   produce_blocks_for_n_rounds( 1 );

   require_all_active();
   for( const auto& p : producers )
      BOOST_REQUIRE_EQUAL( 0u, missed_rounds( p ) );

   // charging resumes once the chain is healthy again
   const name prod = "defproducerm"_n;
   skip_turn( prod );
   skip_turn( prod );
   skip_turn( prod );
   BOOST_REQUIRE( !is_active( prod ) );
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( adjacent_producers_offline_are_deactivated, missed_rounds_tester ) try {
   const std::set<name> offline = { "defproducerc"_n, "defproducerd"_n };
   produce_rounds_without( offline, 4 );

   for( const auto& p : producers )
      BOOST_REQUIRE_EQUAL( offline.count( p ) == 0, is_active( p ) );
} FC_LOG_AND_RETHROW()

// Fewer than a third of the schedule missing its turns are charged ...
BOOST_FIXTURE_TEST_CASE( under_a_third_offline_are_deactivated, missed_rounds_tester ) try {
   const std::set<name> offline = { "defproducerb"_n, "defproducerd"_n, "defproducerf"_n,
                                    "defproducerh"_n, "defproducerj"_n, "defproducerl"_n };
   produce_rounds_without( offline, 4 );

   for( const auto& p : producers )
      BOOST_REQUIRE_EQUAL( offline.count( p ) == 0, is_active( p ) );
} FC_LOG_AND_RETHROW()

// ... but with a third or more the chain cannot finalize. That is a chain-wide problem, such as a network split,
// so nobody is charged.
BOOST_FIXTURE_TEST_CASE( a_third_offline_charges_nobody, missed_rounds_tester ) try {
   const std::set<name> offline = { "defproducerb"_n, "defproducerd"_n, "defproducerf"_n, "defproducerh"_n,
                                    "defproducerj"_n, "defproducerl"_n, "defproducern"_n };
   produce_rounds_without( offline, 6 );

   require_all_active();
   for( const auto& p : producers )
      BOOST_REQUIRE( missed_rounds( p ) <= 1u );
} FC_LOG_AND_RETHROW()

BOOST_AUTO_TEST_CASE( deactivated_under_legacy_consensus ) try {
   missed_rounds_tester t( 21, setup_policy::full_except_do_not_transition_to_savanna );
   const name prod = "defproducerc"_n;

   t.skip_turn( prod );
   t.skip_turn( prod );
   BOOST_REQUIRE( t.is_active( prod ) );
   t.skip_turn( prod );
   BOOST_REQUIRE( !t.is_active( prod ) );
} FC_LOG_AND_RETHROW()

BOOST_AUTO_TEST_SUITE_END()
