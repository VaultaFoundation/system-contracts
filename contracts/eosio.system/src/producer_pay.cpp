#include <eosio.system/eosio.system.hpp>
#include <eosio.token/eosio.token.hpp>

extern "C" {
   __attribute__((eosio_wasm_import))
   uint32_t get_active_producers( uint64_t* producers, uint32_t length );
}

namespace eosiosystem {

   using eosio::current_time_point;
   using eosio::microseconds;
   using eosio::token;

   void system_contract::onblock( ignore<block_header> ) {
      using namespace eosio;

      require_auth(get_self());

      // Deserialize needed fields from block header.
      block_timestamp timestamp;
      name            producer;
      uint16_t        confirmed;
      checksum256     previous_block_id;

      _ds >> timestamp >> producer >> confirmed >> previous_block_id;
      (void)confirmed; // Only to suppress warning since confirmed is not used.

      // Add latest block information to blockinfo table.
      add_to_blockinfo_table(previous_block_id, timestamp);

      // _gstate2.last_block_num is not used anywhere in the system contract code anymore.
      // Although this field is deprecated, we will continue updating it for now until the last_block_num field
      // is eventually completely removed, at which point this line can be removed.
      _gstate2.last_block_num = timestamp;

      /** until activation, no new rewards are paid */
      if( _gstate.thresh_activated_stake_time == time_point() )
         return;

      if( _gstate.last_pervote_bucket_fill == time_point() )  /// start the presses
         _gstate.last_pervote_bucket_fill = current_time_point();


      /**
       * At startup the initial producer may not be one that is registered / elected
       * and therefore there may be no producer object for them.
       */
      auto prod = _producers.find( producer.value );
      if ( prod != _producers.end() ) {
         _gstate.total_unpaid_blocks++;
         _producers.modify( prod, same_payer, [&](auto& p ) {
               p.unpaid_blocks++;
         });
      }

      // A producer deactivated for missed rounds is replaced right away, if a standby can take its place.
      if( track_missed_rounds( timestamp, producer ) )
         update_elected_producers( timestamp );

      /// only update block producers once every minute, block_timestamp is in half seconds
      if( timestamp.slot - _gstate.last_producer_schedule_update.slot > 120 ) {
         update_elected_producers( timestamp );

         if( (timestamp.slot - _gstate.last_name_close.slot) > blocks_per_day ) {
            name_bid_table bids(get_self(), get_self().value);
            auto idx = bids.get_index<"highbid"_n>();
            auto highest = idx.lower_bound( std::numeric_limits<uint64_t>::max()/2 );
            if( highest != idx.end() &&
                highest->high_bid > 0 &&
                (current_time_point() - highest->last_bid_time) > microseconds(useconds_per_day) &&
                _gstate.thresh_activated_stake_time > time_point() &&
                (current_time_point() - _gstate.thresh_activated_stake_time) > microseconds(14 * useconds_per_day)
            ) {
               _gstate.last_name_close = timestamp;
               channel_to_system_fees( names_account, asset( highest->high_bid, core_symbol() ) );

               // logging
               system_contract::logsystemfee_action logsystemfee_act{ get_self(), { {get_self(), active_permission} } };
               logsystemfee_act.send( names_account, asset( highest->high_bid, core_symbol() ), "buy name" );

               idx.modify( highest, same_payer, [&]( auto& b ){
                  b.high_bid = -b.high_bid;
               });
            }
         }
      }
   }

   // The names in the active schedule. eosio::get_active_producers() passes the host a buffer and its size in bytes, but
   // the host reads that size as a count of names and checks 8 bytes of memory for each: 1344 bytes for the 168-byte
   // buffer of 21 names. When the buffer lies closer than that to the end of memory, the check traps and onblock fails.
   // So give the host a buffer as large as what it checks.
   static std::vector<name> active_schedule() {
      const uint32_t bytes = ::get_active_producers( nullptr, 0 );
      std::vector<name> schedule( bytes );
      ::get_active_producers( reinterpret_cast<uint64_t*>(schedule.data()), bytes );
      schedule.resize( bytes / sizeof(name) );
      return schedule;
   }

   bool system_contract::track_missed_rounds( const block_timestamp& timestamp, const name& producer ) {
      constexpr uint32_t tracked_turns = 64; // bits in producer_turns::missed_turns

      producer_turns_singleton turns_singleton( get_self(), get_self().value );
      auto turns = turns_singleton.get_or_default();

      const uint32_t turn = timestamp.slot / producer_repetitions;
      if( turn == turns.last_turn )
         return false; // only the first block of a turn has anything to record

      const std::vector<name> schedule = active_schedule();
      const uint32_t schedule_size = schedule.size();
      const auto schedule_hash = eosio::sha256( reinterpret_cast<const char*>(schedule.data()), schedule_size * sizeof(name) );

      // `producer` made a block in its turn, which ends any run of missed rounds.
      missed_rounds_table missed( get_self(), get_self().value );
      if( auto itr = missed.find( producer.value ); itr != missed.end() )
         missed.erase( itr );

      bool deactivated = false;
      if( turns.last_turn != 0 ) {
         // The turns strictly between last_turn and turn had no block. Bit 0 is this turn, which has a block.
         const uint32_t skipped = turn - turns.last_turn - 1;
         if( skipped + 1 < tracked_turns )
            turns.missed_turns = (turns.missed_turns << (skipped + 1)) | (((1ull << skipped) - 1) << 1);
         else
            turns.missed_turns = ~1ull;

         // Charge each skipped turn to the producer scheduled for it, unless:
         // - the schedule changed since last_turn, so the skipped turns may have been scheduled by the previous one;
         // - a third or more of the turns of the last round had no block. The chain can no longer finalize then, so the
         //   trouble is the chain itself (a halt or a network split), not a few producers.
         const bool within_a_round = skipped > 0 && skipped < schedule_size && schedule_size < tracked_turns;
         const bool same_schedule  = schedule_hash == turns.schedule_hash;
         if( within_a_round && same_schedule && schedule[turn % schedule_size] == producer ) {
            // set bits among the latest schedule_size turns
            const uint32_t missed_in_round = __builtin_popcountll( turns.missed_turns & ((1ull << schedule_size) - 1) );
            if( 3 * missed_in_round < schedule_size ) {
               for( uint32_t t = turns.last_turn + 1; t < turn; ++t ) {
                  deactivated |= record_missed_round( missed, schedule[t % schedule_size], t, schedule_size );
               }
            }
         }
      }

      turns.last_turn     = turn;
      turns.schedule_hash = schedule_hash;
      turns_singleton.set( turns, get_self() );
      return deactivated;
   }

   bool system_contract::record_missed_round( missed_rounds_table& missed, const name& owner, uint32_t turn, uint32_t schedule_size ) {
      const auto prod = _producers.find( owner.value );
      if( prod == _producers.end() )
         return false;

      // The run of missed rounds goes on only if the previous miss was this producer's turn one round earlier.
      // Misses count while the producer is inactive too, so unregistering for its turn and registering again after it
      // does not break the run.
      auto itr = missed.find( owner.value );
      const bool consecutive = itr != missed.end() && turn - itr->last_missed_turn == schedule_size;
      const uint32_t missed_rounds = consecutive ? itr->missed_rounds + 1 : 1;

      if( itr == missed.end() ) {
         missed.emplace( get_self(), [&](auto& m) {
            m.owner            = owner;
            m.missed_rounds    = missed_rounds;
            m.last_missed_turn = turn;
         });
      } else {
         missed.modify( itr, same_payer, [&](auto& m) {
            m.missed_rounds    = missed_rounds;
            m.last_missed_turn = turn;
         });
      }

      if( missed_rounds < max_missed_rounds || !prod->active() )
         return false;

      // Registering again (regproducer) puts the producer back up for election, but only making a block clears its
      // missed rounds, so it is deactivated again if it also misses its next turn.
      _producers.modify( prod, same_payer, [&](auto& p) {
         p.deactivate();
      });
      return true;
   }

   void system_contract::claimrewards( const name& owner ) {
      check(
         eosio::get_sender() == "core.vaulta"_n,
         "EOS has been rebranded to Vaulta. This action must now be called from the core.vaulta contract."
      );
      
      require_auth( owner );

      execute_next_schedule();
      const auto& prod = _producers.get( owner.value, "producer not registered" );
      check( prod.active(), "producer does not have an active key" );

      check( _gstate.thresh_activated_stake_time != time_point(),
                    "cannot claim rewards until the chain is activated (at least 15% of all tokens participate in voting)" );

      const auto ct = current_time_point();

      check( ct - prod.last_claim_time > microseconds(useconds_per_day), "already claimed rewards within past day" );

      const asset token_supply   = token::get_supply(token_account, core_symbol().code() );
      const asset token_max_supply = token::get_max_supply(token_account, core_symbol().code() );
      const asset token_balance = token::get_balance(token_account, get_self(), core_symbol().code() );
      const auto usecs_since_last_fill = (ct - _gstate.last_pervote_bucket_fill).count();

      if( usecs_since_last_fill > 0 && _gstate.last_pervote_bucket_fill > time_point() ) {
         double additional_inflation = (_gstate4.continuous_rate * double(token_supply.amount) * double(usecs_since_last_fill)) / double(useconds_per_year);
         check( additional_inflation <= double(std::numeric_limits<int64_t>::max() - ((1ll << 10) - 1)),
                "overflow in calculating new tokens to be issued; inflation rate is too high" );
         int64_t new_tokens = (additional_inflation < 0.0) ? 0 : static_cast<int64_t>(additional_inflation);

         int64_t to_producers     = (new_tokens * uint128_t(pay_factor_precision)) / _gstate4.inflation_pay_factor;
         int64_t to_savings       = new_tokens - to_producers;
         int64_t to_per_block_pay = (to_producers * uint128_t(pay_factor_precision)) / _gstate4.votepay_factor;
         int64_t to_per_vote_pay  = to_producers - to_per_block_pay;

         if( new_tokens > 0 ) {
            // issue new tokens or use existing eosio token balance
            {
               // issue new tokens if circulating supply does not exceed max supply
               if ( token_supply.amount + new_tokens <= token_max_supply.amount ) {
                  token::issue_action issue_act{ token_account, { {get_self(), active_permission} } };
                  issue_act.send( get_self(), asset(new_tokens, core_symbol()), "issue tokens for producer pay and savings" );

               // use existing eosio token balance if circulating supply exceeds max supply
               } else {
                  check( token_balance.amount >= new_tokens, "insufficient system token balance for claiming rewards");
               }
            }
            {
               token::transfer_action transfer_act{ token_account, { {get_self(), active_permission} } };
               if( to_savings > 0 ) {
                  transfer_act.send( get_self(), saving_account, asset(to_savings, core_symbol()), "unallocated bucket" );
               }
               if( to_per_block_pay > 0 ) {
                  transfer_act.send( get_self(), bpay_account, asset(to_per_block_pay, core_symbol()), "fund per-block bucket" );
               }
               if( to_per_vote_pay > 0 ) {
                  transfer_act.send( get_self(), vpay_account, asset(to_per_vote_pay, core_symbol()), "fund per-vote bucket" );
               }
            }
         }

         _gstate.pervote_bucket          += to_per_vote_pay;
         _gstate.perblock_bucket         += to_per_block_pay;
         _gstate.last_pervote_bucket_fill = ct;
      }

      auto prod2 = _producers2.find( owner.value );

      /// New metric to be used in pervote pay calculation. Instead of vote weight ratio, we combine vote weight and
      /// time duration the vote weight has been held into one metric.
      const auto last_claim_plus_3days = prod.last_claim_time + microseconds(3 * useconds_per_day);

      bool crossed_threshold       = (last_claim_plus_3days <= ct);
      bool updated_after_threshold = true;
      if ( prod2 != _producers2.end() ) {
         updated_after_threshold = (last_claim_plus_3days <= prod2->last_votepay_share_update);
      } else {
         prod2 = _producers2.emplace( owner, [&]( producer_info2& info  ) {
            info.owner                     = owner;
            info.last_votepay_share_update = ct;
         });
      }

      // Note: updated_after_threshold implies cross_threshold (except if claiming rewards when the producers2 table row did not exist).
      // The exception leads to updated_after_threshold to be treated as true regardless of whether the threshold was crossed.
      // This is okay because in this case the producer will not get paid anything either way.
      // In fact it is desired behavior because the producers votes need to be counted in the global total_producer_votepay_share for the first time.

      int64_t producer_per_block_pay = 0;
      if( _gstate.total_unpaid_blocks > 0 ) {
         producer_per_block_pay = (_gstate.perblock_bucket * prod.unpaid_blocks) / _gstate.total_unpaid_blocks;
      }

      double new_votepay_share = update_producer_votepay_share( prod2,
                                    ct,
                                    updated_after_threshold ? 0.0 : prod.total_votes,
                                    true // reset votepay_share to zero after updating
                                 );

      int64_t producer_per_vote_pay = 0;
      if( _gstate2.revision > 0 ) {
         double total_votepay_share = update_total_votepay_share( ct );
         if( total_votepay_share > 0 && !crossed_threshold ) {
            producer_per_vote_pay = int64_t((new_votepay_share * _gstate.pervote_bucket) / total_votepay_share);
            if( producer_per_vote_pay > _gstate.pervote_bucket )
               producer_per_vote_pay = _gstate.pervote_bucket;
         }
      } else {
         if( _gstate.total_producer_vote_weight > 0 ) {
            producer_per_vote_pay = int64_t((_gstate.pervote_bucket * prod.total_votes) / _gstate.total_producer_vote_weight);
         }
      }

      if( producer_per_vote_pay < min_pervote_daily_pay ) {
         producer_per_vote_pay = 0;
      }

      _gstate.pervote_bucket      -= producer_per_vote_pay;
      _gstate.perblock_bucket     -= producer_per_block_pay;
      _gstate.total_unpaid_blocks -= prod.unpaid_blocks;

      update_total_votepay_share( ct, -new_votepay_share, (updated_after_threshold ? prod.total_votes : 0.0) );

      _producers.modify( prod, same_payer, [&](auto& p) {
         p.last_claim_time = ct;
         p.unpaid_blocks   = 0;
      });

      if ( producer_per_block_pay > 0 ) {
         token::transfer_action transfer_act{ token_account, { {bpay_account, active_permission}, {owner, active_permission} } };
         transfer_act.send( bpay_account, owner, asset(producer_per_block_pay, core_symbol()), "producer block pay" );
      }
      if ( producer_per_vote_pay > 0 ) {
         token::transfer_action transfer_act{ token_account, { {vpay_account, active_permission}, {owner, active_permission} } };
         transfer_act.send( vpay_account, owner, asset(producer_per_vote_pay, core_symbol()), "producer vote pay" );
      }
   }

} //namespace eosiosystem