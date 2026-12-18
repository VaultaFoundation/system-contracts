#include <boost/test/unit_test.hpp>
#include <eosio/testing/tester.hpp>
#include <eosio/chain/abi_serializer.hpp>
#include <eosio/chain/global_property_object.hpp>
#include <eosio/chain/wast_to_wasm.hpp>

#include <fc/variant_object.hpp>
#include <random>
#include "contracts.hpp"
#include "test_symbol.hpp"

using namespace eosio::testing;
using namespace eosio;
using namespace eosio::chain;
using namespace eosio::testing;
using namespace fc;

using mvo = fc::mutable_variant_object;

class eosio_msig_tester : public tester {
public:
   eosio_msig_tester() {
      create_accounts( { "eosio.msig"_n, "eosio.stake"_n, "eosio.ram"_n, "eosio.ramfee"_n, "eosio.fees"_n, "alice"_n, "bob"_n, "carol"_n } );
      produce_block();

      auto trace = base_tester::push_action(config::system_account_name, "setpriv"_n,
                                            config::system_account_name,  mutable_variant_object()
                                            ("account", "eosio.msig")
                                            ("is_priv", 1)
      );

      set_code( "eosio.msig"_n, contracts::msig_wasm() );
      set_abi( "eosio.msig"_n, contracts::msig_abi().data() );

      produce_blocks();
      const auto& accnt = control->db().get<account_object,by_name>( "eosio.msig"_n );
      abi_def abi;
      BOOST_REQUIRE_EQUAL(abi_serializer::to_abi(accnt.abi, abi), true);
      abi_ser.set_abi(abi, abi_serializer::create_yield_function(abi_serializer_max_time));
   }

   transaction_trace_ptr create_account_with_resources( account_name a, account_name creator, asset ramfunds, bool multisig,
                                                        asset net = core_sym::from_string("10.0000"), asset cpu = core_sym::from_string("10.0000") ) {
      signed_transaction trx;
      set_transaction_headers(trx);

      authority owner_auth;
      if (multisig) {
         // multisig between account's owner key and creators active permission
         owner_auth = authority(2, {key_weight{get_public_key( a, "owner" ), 1}}, {permission_level_weight{{creator, config::active_name}, 1}});
      } else {
         owner_auth =  authority( get_public_key( a, "owner" ) );
      }

      trx.actions.emplace_back( vector<permission_level>{{creator,config::active_name}},
                                newaccount{
                                   .creator  = creator,
                                   .name     = a,
                                   .owner    = owner_auth,
                                   .active   = authority( get_public_key( a, "active" ) )
                                });

      trx.actions.emplace_back( get_action( "eosio"_n, "buyram"_n, vector<permission_level>{{creator,config::active_name}},
                                            mvo()
                                            ("payer", creator)
                                            ("receiver", a)
                                            ("quant", ramfunds) )
                              );

      trx.actions.emplace_back( get_action( "eosio"_n, "delegatebw"_n, vector<permission_level>{{creator,config::active_name}},
                                            mvo()
                                            ("from", creator)
                                            ("receiver", a)
                                            ("stake_net_quantity", net )
                                            ("stake_cpu_quantity", cpu )
                                            ("transfer", 0 )
                                          )
                                );

      set_transaction_headers(trx);
      trx.sign( get_private_key( creator, "active" ), control->get_chain_id()  );
      return push_transaction( trx );
   }
   void create_currency( name contract, name manager, asset maxsupply ) {
      auto act =  mutable_variant_object()
         ("issuer",       manager )
         ("maximum_supply", maxsupply );

      base_tester::push_action(contract, "create"_n, contract, act );
   }
   void issue( name to, const asset& amount, name manager = config::system_account_name ) {
      base_tester::push_action( "eosio.token"_n, "issue"_n, manager, mutable_variant_object()
                                ("to",      to )
                                ("quantity", amount )
                                ("memo", "")
                                );
   }
   void transfer( name from, name to, const string& amount, name manager = config::system_account_name ) {
      base_tester::push_action( "eosio.token"_n, "transfer"_n, manager, mutable_variant_object()
                                ("from",    from)
                                ("to",      to )
                                ("quantity", asset::from_string(amount) )
                                ("memo", "")
                                );
   }
   asset get_balance( const account_name& act ) {
      //return get_currency_balance( config::system_account_name, symbol(CORE_SYMBOL), act );
      //temporary code. current get_currency_balancy uses table name "accounts"_n from currency.h
      //generic_currency table name is "account"_n.
      const auto& db  = control->db();
      const auto* tbl = db.find<table_id_object, by_code_scope_table>(boost::make_tuple("eosio.token"_n, act, "accounts"_n));
      share_type result = 0;

      // the balance is implied to be 0 if either the table or row does not exist
      if (tbl) {
         const auto *obj = db.find<key_value_object, by_scope_primary>(boost::make_tuple(tbl->id, symbol(CORE_SYM).to_symbol_code()));
         if (obj) {
            // balance is the first field in the serialization
            fc::datastream<const char *> ds(obj->value.data(), obj->value.size());
            fc::raw::unpack(ds, result);
         }
      }
      return asset( result, symbol(CORE_SYM) );
   }

   transaction_trace_ptr push_action( const account_name& signer, const action_name& name, const variant_object& data, bool auth = true ) {
      vector<account_name> accounts;
      if( auth )
         accounts.push_back( signer );
      auto trace = base_tester::push_action( "eosio.msig"_n, name, accounts, data );
      produce_block();
      BOOST_REQUIRE_EQUAL( true, chain_has_transaction(trace->id) );
      return trace;

      /*
         string action_type_name = abi_ser.get_action_type(name);

         action act;
         act.account = "eosio.msig"_n;
         act.name = name;
         act.data = abi_ser.variant_to_binary( action_type_name, data, abi_serializer::create_yield_function(abi_serializer_max_time) );
         //std::cout << "test:\n" << fc::to_hex(act.data.data(), act.data.size()) << " size = " << act.data.size() << std::endl;

         return base_tester::push_action( std::move(act), auth ? uint64_t(signer) : 0 );
      */
   }

   transaction reqauth( account_name from, const vector<permission_level>& auths, const fc::microseconds& max_serialization_time );

   void check_traces(transaction_trace_ptr trace, std::vector<std::map<std::string, name>> res);

   static constexpr name packer = "zzzzzzzzzzzz"_n;
   void setup_packer();
   time_point_sec packed_expiration() const { return time_point_sec( control->head().block_time() + fc::seconds(1000) ); }
   transaction packer_trx( size_t num_actions = 1, size_t data_size = 0 ) const;
   static std::vector<char> pack_trx( const transaction& trx, int pad_index = -1, size_t pad = 0, int* num_varuints = nullptr );
   std::vector<char> nested_trx( const action& outer, const action& inner ) const;
   transaction_trace_ptr propose_packed( name proposal_name, const vector<permission_level>& requested, const std::vector<char>& packed_trx );
   transaction_trace_ptr approve_packed( name proposal_name, const vector<permission_level>& levels );
   transaction_trace_ptr exec_packed( name proposal_name );
   static bool is_canonical( const std::vector<char>& packed_trx );
   static void require_sent_actions( const transaction_trace_ptr& trace, const std::vector<char>& packed_trx );
   static name numbered_name( uint64_t n );

   abi_serializer abi_ser;
};

transaction eosio_msig_tester::reqauth( account_name from, const vector<permission_level>& auths, const fc::microseconds& max_serialization_time ) {
   fc::variants v;
   for ( auto& level : auths ) {
      v.push_back(fc::mutable_variant_object()
                  ("actor", level.actor)
                  ("permission", level.permission)
      );
   }
   fc::variant pretty_trx = fc::mutable_variant_object()
      ("expiration", "2020-01-01T00:30")
      ("ref_block_num", 2)
      ("ref_block_prefix", 3)
      ("max_net_usage_words", 0)
      ("max_cpu_usage_ms", 0)
      ("delay_sec", 0)
      ("actions", fc::variants({
            fc::mutable_variant_object()
               ("account", name(config::system_account_name))
               ("name", "reqauth")
               ("authorization", v)
               ("data", fc::mutable_variant_object() ("from", from) )
               })
      );
   transaction trx;
   abi_serializer::from_variant(pretty_trx, trx, get_resolver(), abi_serializer::create_yield_function(max_serialization_time));
   return trx;
}

void eosio_msig_tester::check_traces(transaction_trace_ptr trace, std::vector<std::map<std::string, name>> res) {
   
   BOOST_REQUIRE( bool(trace) );
   BOOST_REQUIRE_EQUAL( transaction_receipt::executed, trace->receipt->status );
   BOOST_REQUIRE_EQUAL( res.size(), trace->action_traces.size() );

   for (size_t i = 0; i < res.size(); i++) {
      auto cur_action = trace->action_traces.at(i);
      BOOST_REQUIRE_EQUAL( res[i]["receiver"], cur_action.receiver );
      BOOST_REQUIRE_EQUAL( res[i]["act_name"], cur_action.act.name );
   }
}

void eosio_msig_tester::setup_packer() {
   create_accounts( { packer } );
   set_authority( packer, packer, authority( get_public_key( packer, "active" ) ), config::active_name );
   link_authority( packer, packer, packer, packer );
   link_authority( packer, "eosio.msig"_n, packer, "approve"_n );
   produce_block();
}

transaction eosio_msig_tester::packer_trx( size_t num_actions, size_t data_size ) const {
   transaction trx;
   trx.expiration = packed_expiration();
   for( size_t i = 0; i < num_actions; ++i ) {
      trx.actions.emplace_back( vector<permission_level>{{ packer, config::active_name }}, packer, numbered_name(i),
                                bytes( data_size, char(i + 1) ) );
   }
   return trx;
}

std::vector<char> eosio_msig_tester::pack_trx( const transaction& trx, int pad_index, size_t pad, int* num_varuints ) {
   std::vector<char> out;
   int index = 0;
   auto put_raw = [&]( const auto& v ) { auto b = fc::raw::pack( v ); out.insert( out.end(), b.begin(), b.end() ); };
   auto put_varuint = [&]( uint32_t v ) {
      const size_t extra = ( index++ == pad_index ) ? pad : 0;
      do {
         uint8_t b = v & 0x7f;
         v >>= 7;
         if( v || extra ) b |= 0x80;
         out.push_back( char(b) );
      } while( v );
      for( size_t i = 0; i < extra; ++i )
         out.push_back( i + 1 < extra ? '\x80' : '\x00' );
   };
   auto put_actions = [&]( const vector<action>& acts ) {
      put_varuint( acts.size() );
      for( const auto& act : acts ) {
         put_raw( act.account );
         put_raw( act.name );
         put_varuint( act.authorization.size() );
         for( const auto& level : act.authorization ) put_raw( level );
         put_varuint( act.data.size() );
         out.insert( out.end(), act.data.begin(), act.data.end() );
      }
   };
   put_raw( trx.expiration );
   put_raw( trx.ref_block_num );
   put_raw( trx.ref_block_prefix );
   put_varuint( trx.max_net_usage_words.value );
   put_raw( trx.max_cpu_usage_ms );
   put_varuint( trx.delay_sec.value );
   put_actions( trx.context_free_actions );
   put_actions( trx.actions );
   put_varuint( 0 );
   if( num_varuints ) *num_varuints = index;
   return out;
}

std::vector<char> eosio_msig_tester::nested_trx( const action& outer, const action& inner ) const {
   const std::vector<char> zero = { '\x80', '\x80', '\x80', '\x80', '\x80' };
   const std::vector<char> one  = { '\x81', '\x80', '\x80', '\x80', '\x80' };
   std::vector<char> out;
   auto put     = [&]( const std::vector<char>& v ) { out.insert( out.end(), v.begin(), v.end() ); };
   auto put_raw = [&]( const auto& v ) { put( fc::raw::pack( v ) ); };

   put_raw( packed_expiration() );
   put_raw( uint16_t(0) );
   put_raw( uint32_t(0) );
   put( zero );
   out.push_back('\x80');
   put( zero );
   put( zero );
   put( one );
   put_raw( outer.account );
   put_raw( outer.name );
   put( one );
   put_raw( outer.authorization.at(0) );
   put( zero );
   put( zero );
   out.insert( out.end(), 4, '\0' );
   put_raw( std::vector<action>{ inner } );
   out.push_back(0);
   return out;
}

transaction_trace_ptr eosio_msig_tester::propose_packed( name proposal_name, const vector<permission_level>& requested,
                                                         const std::vector<char>& packed_trx ) {
   action act;
   act.account = "eosio.msig"_n;
   act.name = "propose"_n;
   act.authorization = { permission_level{ packer, config::active_name } };
   act.data = fc::raw::pack( packer );
   auto append = [&]( const std::vector<char>& v ) { act.data.insert( act.data.end(), v.begin(), v.end() ); };
   append( fc::raw::pack( proposal_name ) );
   append( fc::raw::pack( requested ) );
   append( packed_trx );

   signed_transaction trx;
   trx.actions.push_back( std::move(act) );
   set_transaction_headers( trx );
   trx.sign( get_private_key( packer, "active" ), control->get_chain_id() );
   return push_transaction( trx );
}

transaction_trace_ptr eosio_msig_tester::approve_packed( name proposal_name, const vector<permission_level>& levels ) {
   signed_transaction trx;
   for( const auto& level : levels ) {
      trx.actions.push_back( get_action( "eosio.msig"_n, "approve"_n, { level }, mvo()
                     ("proposer",      packer)
                     ("proposal_name", proposal_name)
                     ("level",         level)
      ) );
   }
   set_transaction_headers( trx );
   trx.sign( get_private_key( packer, "active" ), control->get_chain_id() );
   return push_transaction( trx );
}

transaction_trace_ptr eosio_msig_tester::exec_packed( name proposal_name ) {
   return push_action( packer, "exec"_n, mvo()
                  ("proposer",      packer)
                  ("proposal_name", proposal_name)
                  ("executer",      packer)
   );
}

bool eosio_msig_tester::is_canonical( const std::vector<char>& packed_trx ) {
   try {
      return fc::raw::pack( fc::raw::unpack<transaction>( packed_trx ) ) == packed_trx;
   } catch( const fc::exception& ) {
      return false;
   } catch( const std::exception& ) {
      return false;
   }
}

void eosio_msig_tester::require_sent_actions( const transaction_trace_ptr& trace, const std::vector<char>& packed_trx ) {
   const auto authorized = fc::raw::unpack<transaction>( packed_trx );
   std::vector<action> sent;
   for( const auto& at : trace->action_traces ) {
      if( at.creator_action_ordinal.value == 1 && at.receiver == at.act.account ) sent.push_back( at.act );
   }
   BOOST_REQUIRE_EQUAL( sent.size(), authorized.actions.size() );
   for( size_t i = 0; i < sent.size(); ++i ) {
      BOOST_REQUIRE_EQUAL( sent[i].account, authorized.actions[i].account );
      BOOST_REQUIRE_EQUAL( sent[i].name, authorized.actions[i].name );
      BOOST_REQUIRE( sent[i].authorization == authorized.actions[i].authorization );
      BOOST_REQUIRE( sent[i].data == authorized.actions[i].data );
   }
}

name eosio_msig_tester::numbered_name( uint64_t n ) {
   static const char charset[] = "abcdefghijklmnopqrstuvwxyz";
   std::string str( 8, 'a' );
   for( size_t i = 0; i < str.size(); ++i, n /= 26 ) str[i] = charset[n % 26];
   return name( str );
}

BOOST_AUTO_TEST_SUITE(eosio_msig_tests)

BOOST_FIXTURE_TEST_CASE( propose_approve_execute, eosio_msig_tester ) try {
   auto trx = reqauth( "alice"_n, {permission_level{"alice"_n, config::active_name}}, abi_serializer_max_time );

   push_action( "alice"_n, "propose"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("trx",           trx)
                  ("requested", vector<permission_level>{{ "alice"_n, config::active_name }})
   );

   //fail to execute before approval
   BOOST_REQUIRE_EXCEPTION( push_action( "alice"_n, "exec"_n, mvo()
                                          ("proposer",      "alice")
                                          ("proposal_name", "first")
                                          ("executer",      "alice")
                            ),
                            eosio_assert_message_exception,
                            eosio_assert_message_is("transaction authorization failed")
   );

   //approve and execute
   push_action( "alice"_n, "approve"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("level",         permission_level{ "alice"_n, config::active_name })
   );

   transaction_trace_ptr trace = push_action( "alice"_n, "exec"_n, mvo()
                                             ("proposer",      "alice")
                                             ("proposal_name", "first")
                                             ("executer",      "alice")
   );

   check_traces( trace, {
                        {{"receiver", "eosio.msig"_n}, {"act_name", "exec"_n}},
                        {{"receiver", config::system_account_name}, {"act_name", "reqauth"_n}}
                        } );
} FC_LOG_AND_RETHROW()


BOOST_FIXTURE_TEST_CASE( propose_approve_unapprove, eosio_msig_tester ) try {
   auto trx = reqauth( "alice"_n, {permission_level{"alice"_n, config::active_name}}, abi_serializer_max_time );

   push_action( "alice"_n, "propose"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("trx",           trx)
                  ("requested", vector<permission_level>{{ "alice"_n, config::active_name }})
   );

   push_action( "alice"_n, "approve"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("level",         permission_level{ "alice"_n, config::active_name })
   );

   push_action( "alice"_n, "unapprove"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("level",         permission_level{ "alice"_n, config::active_name })
   );

   BOOST_REQUIRE_EXCEPTION( push_action( "alice"_n, "exec"_n, mvo()
                                          ("proposer",      "alice")
                                          ("proposal_name", "first")
                                          ("executer",      "alice")
                            ),
                            eosio_assert_message_exception,
                            eosio_assert_message_is("transaction authorization failed")
   );

} FC_LOG_AND_RETHROW()


BOOST_FIXTURE_TEST_CASE( propose_approve_by_two, eosio_msig_tester ) try {
   auto trx = reqauth( "alice"_n, vector<permission_level>{ { "alice"_n, config::active_name }, { "bob"_n, config::active_name } }, abi_serializer_max_time );
   push_action( "alice"_n, "propose"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("trx",           trx)
                  ("requested", vector<permission_level>{ { "alice"_n, config::active_name }, { "bob"_n, config::active_name } })
   );

   //approve by alice
   push_action( "alice"_n, "approve"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("level",         permission_level{ "alice"_n, config::active_name })
   );

   //fail because approval by bob is missing

   BOOST_REQUIRE_EXCEPTION( push_action( "alice"_n, "exec"_n, mvo()
                                          ("proposer",      "alice")
                                          ("proposal_name", "first")
                                          ("executer",      "alice")
                            ),
                            eosio_assert_message_exception,
                            eosio_assert_message_is("transaction authorization failed")
   );

   //approve by bob and execute
   push_action( "bob"_n, "approve"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("level",         permission_level{ "bob"_n, config::active_name })
   );

   transaction_trace_ptr trace = push_action( "alice"_n, "exec"_n, mvo()
                                            ("proposer",      "alice")
                                            ("proposal_name", "first")
                                            ("executer",      "alice")
   );

   check_traces( trace, {
                     {{"receiver", "eosio.msig"_n}, {"act_name", "exec"_n}},
                     {{"receiver", config::system_account_name}, {"act_name", "reqauth"_n}}
                     } );
} FC_LOG_AND_RETHROW()


BOOST_FIXTURE_TEST_CASE( propose_with_wrong_requested_auth, eosio_msig_tester ) try {
   auto trx = reqauth( "alice"_n, vector<permission_level>{ { "alice"_n, config::active_name },  { "bob"_n, config::active_name } }, abi_serializer_max_time );
   //try with not enough requested auth
   BOOST_REQUIRE_EXCEPTION( push_action( "alice"_n, "propose"_n, mvo()
                                             ("proposer",      "alice")
                                             ("proposal_name", "third")
                                             ("trx",           trx)
                                             ("requested", vector<permission_level>{ { "alice"_n, config::active_name } } )
                            ),
                            eosio_assert_message_exception,
                            eosio_assert_message_is("transaction authorization failed")
   );

} FC_LOG_AND_RETHROW()


BOOST_FIXTURE_TEST_CASE( big_transaction, eosio_msig_tester ) try {
   //change `default_max_inline_action_size` to 512 KB
   eosio::chain::chain_config params = control->get_global_properties().configuration;
   params.max_inline_action_size = 512 * 1024;
   base_tester::push_action( config::system_account_name, "setparams"_n, config::system_account_name, mutable_variant_object()
                              ("params", params) );

   produce_blocks();

   vector<permission_level> perm = { { "alice"_n, config::active_name }, { "bob"_n, config::active_name } };
   auto wasm = contracts::util::exchange_wasm();

   fc::variant pretty_trx = fc::mutable_variant_object()
      ("expiration", "2020-01-01T00:30")
      ("ref_block_num", 2)
      ("ref_block_prefix", 3)
      ("max_net_usage_words", 0)
      ("max_cpu_usage_ms", 0)
      ("delay_sec", 0)
      ("actions", fc::variants({
            fc::mutable_variant_object()
               ("account", name(config::system_account_name))
               ("name", "setcode")
               ("authorization", perm)
               ("data", fc::mutable_variant_object()
                ("account", "alice")
                ("vmtype", 0)
                ("vmversion", 0)
                ("code", bytes( wasm.begin(), wasm.end() ))
               )
               })
      );

   transaction trx;
   abi_serializer::from_variant(pretty_trx, trx, get_resolver(), abi_serializer::create_yield_function(abi_serializer_max_time));

   push_action( "alice"_n, "propose"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("trx",           trx)
                  ("requested", perm)
   );

   //approve by alice
   push_action( "alice"_n, "approve"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("level",         permission_level{ "alice"_n, config::active_name })
   );
   //approve by bob and execute
   push_action( "bob"_n, "approve"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("level",         permission_level{ "bob"_n, config::active_name })
   );

   transaction_trace_ptr trace = push_action( "alice"_n, "exec"_n, mvo()
                                            ("proposer",      "alice")
                                            ("proposal_name", "first")
                                            ("executer",      "alice")
   );

   check_traces( trace, {
                        {{"receiver", "eosio.msig"_n}, {"act_name", "exec"_n}},
                        {{"receiver", config::system_account_name}, {"act_name", "setcode"_n}}
                        } );
} FC_LOG_AND_RETHROW()



BOOST_FIXTURE_TEST_CASE( update_system_contract_all_approve, eosio_msig_tester ) try {

   // required to set up the link between (eosio active) and (eosio.prods active)
   //
   //                  eosio active
   //                       |
   //             eosio.prods active (2/3 threshold)
   //             /         |        \             <--- implicitly updated in onblock action
   // alice active     bob active   carol active

   set_authority(
      config::system_account_name,
      config::active_name,
      authority( 1,
                 vector<key_weight>{{get_private_key(config::system_account_name, "active").get_public_key(), 1}},
                 vector<permission_level_weight>{{{"eosio.prods"_n, config::active_name}, 1}}
      ),
      config::owner_name,
      {{config::system_account_name, config::active_name}},
      {get_private_key(config::system_account_name, "active")}
   );

   set_producers( {"alice"_n,"bob"_n,"carol"_n} );
   produce_blocks(50);

   create_accounts( { "eosio.token"_n, "eosio.rex"_n } );
   set_code( "eosio.token"_n, contracts::token_wasm() );
   set_abi( "eosio.token"_n, contracts::token_abi().data() );

   create_currency( "eosio.token"_n, config::system_account_name, core_sym::from_string("10000000000.0000") );
   issue(config::system_account_name, core_sym::from_string("1000000000.0000"));
   BOOST_REQUIRE_EQUAL( core_sym::from_string("1000000000.0000"),
                        get_balance(config::system_account_name) + get_balance("eosio.ramfee"_n) + get_balance("eosio.stake"_n) + get_balance("eosio.ram"_n) );

   set_code( config::system_account_name, contracts::system_wasm() );
   set_abi( config::system_account_name, contracts::system_abi().data() );
   base_tester::push_action( config::system_account_name, "init"_n,
                             config::system_account_name,  mutable_variant_object()
                              ("version", 0)
                              ("core", CORE_SYM_STR)
   );
   produce_blocks();
   create_account_with_resources( "alice1111111"_n, "eosio"_n, core_sym::from_string("1.0000"), false );
   create_account_with_resources( "bob111111111"_n, "eosio"_n, core_sym::from_string("0.4500"), false );
   create_account_with_resources( "carol1111111"_n, "eosio"_n, core_sym::from_string("1.0000"), false );

   BOOST_REQUIRE_EQUAL( core_sym::from_string("1000000000.0000"),
                        get_balance(config::system_account_name) + get_balance("eosio.ramfee"_n) + get_balance("eosio.stake"_n)
                        + get_balance("eosio.ram"_n) + get_balance("eosio.fees"_n) );

   vector<permission_level> perm = { { "alice"_n, config::active_name }, { "bob"_n, config::active_name },
      {"carol"_n, config::active_name} };

   vector<permission_level> action_perm = {{"eosio"_n, config::active_name}};

   auto wasm = contracts::util::reject_all_wasm();

   fc::variant pretty_trx = fc::mutable_variant_object()
      ("expiration", "2020-01-01T00:30")
      ("ref_block_num", 2)
      ("ref_block_prefix", 3)
      ("max_net_usage_words", 0)
      ("max_cpu_usage_ms", 0)
      ("delay_sec", 0)
      ("actions", fc::variants({
            fc::mutable_variant_object()
               ("account", name(config::system_account_name))
               ("name", "setcode")
               ("authorization", action_perm)
               ("data", fc::mutable_variant_object()
                ("account", name(config::system_account_name))
                ("vmtype", 0)
                ("vmversion", 0)
                ("code", bytes( wasm.begin(), wasm.end() ))
               )
               })
      );

   transaction trx;
   abi_serializer::from_variant(pretty_trx, trx, get_resolver(), abi_serializer::create_yield_function(abi_serializer_max_time));

   // propose action
   push_action( "alice"_n, "propose"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("trx",           trx)
                  ("requested", perm)
   );

   //approve by alice
   push_action( "alice"_n, "approve"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("level",         permission_level{ "alice"_n, config::active_name })
   );
   //approve by bob
   push_action( "bob"_n, "approve"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("level",         permission_level{ "bob"_n, config::active_name })
   );
   //approve by carol
   push_action( "carol"_n, "approve"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("level",         permission_level{ "carol"_n, config::active_name })
   );

   // execute by alice to replace the eosio system contract
   transaction_trace_ptr trace = push_action( "alice"_n, "exec"_n, mvo()
                                             ("proposer",      "alice")
                                             ("proposal_name", "first")
                                             ("executer",      "alice")
   );

   check_traces( trace, {
                        {{"receiver", "eosio.msig"_n}, {"act_name", "exec"_n}},
                        {{"receiver", config::system_account_name}, {"act_name", "setcode"_n}}
                        } );
   
   // can't create account because system contract was replaced by the reject_all contract
   BOOST_REQUIRE_EXCEPTION( create_account_with_resources( "alice1111112"_n, "eosio"_n, core_sym::from_string("1.0000"), false ),
                            eosio_assert_message_exception, eosio_assert_message_is("rejecting all actions")

   );
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( update_system_contract_major_approve, eosio_msig_tester ) try {

   // set up the link between (eosio active) and (eosio.prods active)
   set_authority(
      config::system_account_name,
      config::active_name,
      authority( 1,
                 vector<key_weight>{{get_private_key(config::system_account_name, "active").get_public_key(), 1}},
                 vector<permission_level_weight>{{{"eosio.prods"_n, config::active_name}, 1}}
      ),
      config::owner_name,
      {{config::system_account_name, config::active_name}},
      {get_private_key(config::system_account_name, "active")}
   );

   create_accounts( { "apple"_n } );
   set_producers( {"alice"_n,"bob"_n,"carol"_n, "apple"_n} );
   produce_blocks(50);

   create_accounts( { "eosio.token"_n, "eosio.rex"_n } );
   set_code( "eosio.token"_n, contracts::token_wasm() );
   set_abi( "eosio.token"_n, contracts::token_abi().data() );

   create_currency( "eosio.token"_n, config::system_account_name, core_sym::from_string("10000000000.0000") );
   issue(config::system_account_name, core_sym::from_string("1000000000.0000"));
   BOOST_REQUIRE_EQUAL( core_sym::from_string("1000000000.0000"), get_balance( config::system_account_name ) );

   set_code( config::system_account_name, contracts::system_wasm() );
   set_abi( config::system_account_name, contracts::system_abi().data() );
   base_tester::push_action( config::system_account_name, "init"_n,
                             config::system_account_name,  mutable_variant_object()
                                 ("version", 0)
                                 ("core", CORE_SYM_STR)
   );
   produce_blocks();

   create_account_with_resources( "alice1111111"_n, "eosio"_n, core_sym::from_string("1.0000"), false );
   create_account_with_resources( "bob111111111"_n, "eosio"_n, core_sym::from_string("0.4500"), false );
   create_account_with_resources( "carol1111111"_n, "eosio"_n, core_sym::from_string("1.0000"), false );

   BOOST_REQUIRE_EQUAL( core_sym::from_string("1000000000.0000"),
                        get_balance(config::system_account_name) + get_balance("eosio.ramfee"_n) + get_balance("eosio.stake"_n)
                        + get_balance("eosio.ram"_n) + get_balance("eosio.fees"_n) );

   vector<permission_level> perm = { { "alice"_n, config::active_name }, { "bob"_n, config::active_name },
      {"carol"_n, config::active_name}, {"apple"_n, config::active_name}};

   vector<permission_level> action_perm = {{"eosio"_n, config::active_name}};

   auto wasm = contracts::util::reject_all_wasm();

   fc::variant pretty_trx = fc::mutable_variant_object()
      ("expiration", "2020-01-01T00:30")
      ("ref_block_num", 2)
      ("ref_block_prefix", 3)
      ("max_net_usage_words", 0)
      ("max_cpu_usage_ms", 0)
      ("delay_sec", 0)
      ("actions", fc::variants({
            fc::mutable_variant_object()
               ("account", name(config::system_account_name))
               ("name", "setcode")
               ("authorization", action_perm)
               ("data", fc::mutable_variant_object()
                ("account", name(config::system_account_name))
                ("vmtype", 0)
                ("vmversion", 0)
                ("code", bytes( wasm.begin(), wasm.end() ))
               )
               })
      );

   transaction trx;
   abi_serializer::from_variant(pretty_trx, trx, get_resolver(), abi_serializer::create_yield_function(abi_serializer_max_time));

   // propose action
   push_action( "alice"_n, "propose"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("trx",           trx)
                  ("requested", perm)
   );

   //approve by alice
   push_action( "alice"_n, "approve"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("level",         permission_level{ "alice"_n, config::active_name })
   );
   //approve by bob
   push_action( "bob"_n, "approve"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("level",         permission_level{ "bob"_n, config::active_name })
   );

   // not enough approvers
   BOOST_REQUIRE_EXCEPTION(
      push_action( "alice"_n, "exec"_n, mvo()
                     ("proposer",      "alice")
                     ("proposal_name", "first")
                     ("executer",      "alice")
      ),
      eosio_assert_message_exception, eosio_assert_message_is("transaction authorization failed")
   );

   //approve by apple
   push_action( "apple"_n, "approve"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("level",         permission_level{ "apple"_n, config::active_name })
   );
   // execute by another producer different from proposer
   transaction_trace_ptr trace = push_action( "apple"_n, "exec"_n, mvo()
                                             ("proposer",      "alice")
                                             ("proposal_name", "first")
                                             ("executer",      "apple")
   );

   check_traces( trace, {
                        {{"receiver", "eosio.msig"_n}, {"act_name", "exec"_n}},
                        {{"receiver", config::system_account_name}, {"act_name", "setcode"_n}}
                        } );
   
   // can't create account because system contract was replaced by the reject_all contract
   BOOST_REQUIRE_EXCEPTION( create_account_with_resources( "alice1111112"_n, "eosio"_n, core_sym::from_string("1.0000"), false ),
                            eosio_assert_message_exception, eosio_assert_message_is("rejecting all actions")

   );
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( propose_approve_invalidate, eosio_msig_tester ) try {
   auto trx = reqauth( "alice"_n, {permission_level{"alice"_n, config::active_name}}, abi_serializer_max_time );

   push_action( "alice"_n, "propose"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("trx",           trx)
                  ("requested", vector<permission_level>{{ "alice"_n, config::active_name }})
   );

   //fail to execute before approval
   BOOST_REQUIRE_EXCEPTION( push_action( "alice"_n, "exec"_n, mvo()
                                          ("proposer",      "alice")
                                          ("proposal_name", "first")
                                          ("executer",      "alice")
                            ),
                            eosio_assert_message_exception,
                            eosio_assert_message_is("transaction authorization failed")
   );

   //approve
   push_action( "alice"_n, "approve"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("level",         permission_level{ "alice"_n, config::active_name })
   );

   //invalidate
   push_action( "alice"_n, "invalidate"_n, mvo()
                  ("account",      "alice")
   );

   //fail to execute after invalidation
   BOOST_REQUIRE_EXCEPTION( push_action( "alice"_n, "exec"_n, mvo()
                                          ("proposer",      "alice")
                                          ("proposal_name", "first")
                                          ("executer",      "alice")
                            ),
                            eosio_assert_message_exception,
                            eosio_assert_message_is("transaction authorization failed")
   );
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( propose_invalidate_approve, eosio_msig_tester ) try {
   auto trx = reqauth( "alice"_n, {permission_level{"alice"_n, config::active_name}}, abi_serializer_max_time );

   push_action( "alice"_n, "propose"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("trx",           trx)
                  ("requested", vector<permission_level>{{ "alice"_n, config::active_name }})
   );

   //fail to execute before approval
   BOOST_REQUIRE_EXCEPTION( push_action( "alice"_n, "exec"_n, mvo()
                                          ("proposer",      "alice")
                                          ("proposal_name", "first")
                                          ("executer",      "alice")
                            ),
                            eosio_assert_message_exception,
                            eosio_assert_message_is("transaction authorization failed")
   );

   //invalidate
   push_action( "alice"_n, "invalidate"_n, mvo()
                  ("account",      "alice")
   );

   //approve
   push_action( "alice"_n, "approve"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("level",         permission_level{ "alice"_n, config::active_name })
   );

   transaction_trace_ptr trace = push_action( "bob"_n, "exec"_n, mvo()
                                            ("proposer",      "alice")
                                            ("proposal_name", "first")
                                            ("executer",      "bob")
   );

   check_traces( trace, {
                        {{"receiver", "eosio.msig"_n}, {"act_name", "exec"_n}},
                        {{"receiver", config::system_account_name}, {"act_name", "reqauth"_n}}
                        } );
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( approve_execute_old, eosio_msig_tester ) try {
   set_code( "eosio.msig"_n, contracts::util::msig_wasm_old() );
   set_abi( "eosio.msig"_n, contracts::util::msig_abi_old().data() );
   produce_blocks();

   //propose with old version of eosio.msig
   auto trx = reqauth( "alice"_n, {permission_level{"alice"_n, config::active_name}}, abi_serializer_max_time );
   push_action( "alice"_n, "propose"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("trx",           trx)
                  ("requested", vector<permission_level>{{ "alice"_n, config::active_name }})
   );

   set_code( "eosio.msig"_n, contracts::msig_wasm() );
   set_abi( "eosio.msig"_n, contracts::msig_abi().data() );
   produce_blocks();

   //approve and execute with new version
   push_action( "alice"_n, "approve"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("level",         permission_level{ "alice"_n, config::active_name })
   );

   transaction_trace_ptr trace = push_action( "alice"_n, "exec"_n, mvo()
                                            ("proposer",      "alice")
                                            ("proposal_name", "first")
                                            ("executer",      "alice")
   );
   check_traces( trace, {
                        {{"receiver", "eosio.msig"_n}, {"act_name", "exec"_n}},
                        {{"receiver", config::system_account_name}, {"act_name", "reqauth"_n}}
                        } );
} FC_LOG_AND_RETHROW()


BOOST_FIXTURE_TEST_CASE( approve_unapprove_old, eosio_msig_tester ) try {
   set_code( "eosio.msig"_n, contracts::util::msig_wasm_old() );
   set_abi( "eosio.msig"_n, contracts::util::msig_abi_old().data() );
   produce_blocks();

   //propose with old version of eosio.msig
   auto trx = reqauth( "alice"_n, {permission_level{"alice"_n, config::active_name}}, abi_serializer_max_time );
   push_action( "alice"_n, "propose"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("trx",           trx)
                  ("requested", vector<permission_level>{{ "alice"_n, config::active_name }})
   );

   //approve with old version
   push_action( "alice"_n, "approve"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("level",         permission_level{ "alice"_n, config::active_name })
   );

   set_code( "eosio.msig"_n, contracts::msig_wasm() );
   set_abi( "eosio.msig"_n, contracts::msig_abi().data() );
   produce_blocks();

   //unapprove with old version
   push_action( "alice"_n, "unapprove"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("level",         permission_level{ "alice"_n, config::active_name })
   );

   BOOST_REQUIRE_EXCEPTION( push_action( "alice"_n, "exec"_n, mvo()
                                          ("proposer",      "alice")
                                          ("proposal_name", "first")
                                          ("executer",      "alice")
                            ),
                            eosio_assert_message_exception,
                            eosio_assert_message_is("transaction authorization failed")
   );

} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( approve_by_two_old, eosio_msig_tester ) try {
   set_code( "eosio.msig"_n, contracts::util::msig_wasm_old() );
   set_abi( "eosio.msig"_n, contracts::util::msig_abi_old().data() );
   produce_blocks();

   auto trx = reqauth( "alice"_n, vector<permission_level>{ { "alice"_n, config::active_name }, { "bob"_n, config::active_name } }, abi_serializer_max_time );
   push_action( "alice"_n, "propose"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("trx",           trx)
                  ("requested", vector<permission_level>{ { "alice"_n, config::active_name }, { "bob"_n, config::active_name } })
   );

   //approve by alice
   push_action( "alice"_n, "approve"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("level",         permission_level{ "alice"_n, config::active_name })
   );

   set_code( "eosio.msig"_n, contracts::msig_wasm() );
   set_abi( "eosio.msig"_n, contracts::msig_abi().data() );
   produce_blocks();

   //fail because approval by bob is missing
   BOOST_REQUIRE_EXCEPTION( push_action( "alice"_n, "exec"_n, mvo()
                                          ("proposer",      "alice")
                                          ("proposal_name", "first")
                                          ("executer",      "alice")
                            ),
                            eosio_assert_message_exception,
                            eosio_assert_message_is("transaction authorization failed")
   );

   //approve and execute with new version
   push_action( "bob"_n, "approve"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("level",         permission_level{ "bob"_n, config::active_name })
   );

   transaction_trace_ptr trace = push_action( "alice"_n, "exec"_n, mvo()
                                            ("proposer",      "alice")
                                            ("proposal_name", "first")
                                            ("executer",      "alice")
   );
   check_traces( trace, {
                        {{"receiver", "eosio.msig"_n}, {"act_name", "exec"_n}},
                        {{"receiver", config::system_account_name}, {"act_name", "reqauth"_n}}
                        } );

} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( approve_with_hash, eosio_msig_tester ) try {
   auto trx = reqauth( "alice"_n, {permission_level{"alice"_n, config::active_name}}, abi_serializer_max_time );
   auto trx_hash = fc::sha256::hash( trx );
   auto not_trx_hash = fc::sha256::hash( trx_hash );

   push_action( "alice"_n, "propose"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("trx",           trx)
                  ("requested", vector<permission_level>{{ "alice"_n, config::active_name }})
   );

   //fail to approve with incorrect hash
   BOOST_REQUIRE_EXCEPTION( push_action( "alice"_n, "approve"_n, mvo()
                                          ("proposer",      "alice")
                                          ("proposal_name", "first")
                                          ("level",         permission_level{ "alice"_n, config::active_name })
                                          ("proposal_hash", not_trx_hash)
                            ),
                            eosio::chain::crypto_api_exception,
                            fc_exception_message_is("hash mismatch")
   );

   //approve and execute
   push_action( "alice"_n, "approve"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("level",         permission_level{ "alice"_n, config::active_name })
                  ("proposal_hash", trx_hash)
   );
   
   transaction_trace_ptr trace = push_action( "alice"_n, "exec"_n, mvo()
                                            ("proposer",      "alice")
                                            ("proposal_name", "first")
                                            ("executer",      "alice")
   );
   check_traces( trace, {
                        {{"receiver", "eosio.msig"_n}, {"act_name", "exec"_n}},
                        {{"receiver", config::system_account_name}, {"act_name", "reqauth"_n}}
                        } );
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( switch_proposal_and_fail_approve_with_hash, eosio_msig_tester ) try {
   auto trx1 = reqauth( "alice"_n, {permission_level{"alice"_n, config::active_name}}, abi_serializer_max_time );
   auto trx1_hash = fc::sha256::hash( trx1 );

   push_action( "alice"_n, "propose"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("trx",           trx1)
                  ("requested", vector<permission_level>{{ "alice"_n, config::active_name }})
   );

   auto trx2 = reqauth( "alice"_n,
                       { permission_level{"alice"_n, config::active_name},
                         permission_level{"alice"_n, config::owner_name}  },
                       abi_serializer_max_time );

   push_action( "alice"_n, "cancel"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("canceler",       "alice")
   );

   push_action( "alice"_n, "propose"_n, mvo()
                  ("proposer",      "alice")
                  ("proposal_name", "first")
                  ("trx",           trx2)
                  ("requested", vector<permission_level>{ { "alice"_n, config::active_name },
                                                          { "alice"_n, config::owner_name } })
   );

   //fail to approve with hash meant for old proposal
   BOOST_REQUIRE_EXCEPTION( push_action( "alice"_n, "approve"_n, mvo()
                                          ("proposer",      "alice")
                                          ("proposal_name", "first")
                                          ("level",         permission_level{ "alice"_n, config::active_name })
                                          ("proposal_hash", trx1_hash)
                            ),
                            eosio::chain::crypto_api_exception,
                            fc_exception_message_is("hash mismatch")
   );
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( sendinline, eosio_msig_tester ) try {
   create_accounts( {"sendinline"_n} );
   set_code( "sendinline"_n, system_contracts::testing::test_contracts::sendinline_wasm() );
   set_abi( "sendinline"_n, system_contracts::testing::test_contracts::sendinline_abi().data() );

   create_accounts( {"wrongcon"_n} );
   set_code( "wrongcon"_n, system_contracts::testing::test_contracts::sendinline_wasm() );
   set_abi( "wrongcon"_n, system_contracts::testing::test_contracts::sendinline_abi().data() );
   produce_blocks();

   action act = get_action( config::system_account_name, "reqauth"_n, {}, mvo()("from", "alice"));

   BOOST_REQUIRE_EXCEPTION( base_tester::push_action( "sendinline"_n, "send"_n, "bob"_n, mvo()
                                                       ("contract", "eosio")
                                                       ("action_name", "reqauth")
                                                       ("auths", std::vector<permission_level>{ {"alice"_n, config::active_name} })
                                                       ("payload", act.data)
                          ),
                          unsatisfied_authorization,
                          fc_exception_message_starts_with("transaction declares authority")
   );

   base_tester::push_action(config::system_account_name, "updateauth"_n, "alice"_n, mvo()
                              ("account", "alice")
                              ("permission", "perm")
                              ("parent", "active")
                              ("auth",  authority{ 1, {}, {permission_level_weight{ {"sendinline"_n, config::active_name}, 1}}, {} })
   );
   produce_blocks();

   base_tester::push_action( config::system_account_name, "linkauth"_n, "alice"_n, mvo()
                              ("account", "alice")
                              ("code", "eosio")
                              ("type", "reqauth")
                              ("requirement", "perm")
   );
   produce_blocks();

   transaction_trace_ptr trace = base_tester::push_action( "sendinline"_n, "send"_n, "bob"_n, mvo()
                                                            ("contract", "eosio")
                                                            ("action_name", "reqauth")
                                                            ("auths", std::vector<permission_level>{ {"alice"_n, "perm"_n} })
                                                            ("payload", act.data)
   );
   check_traces( trace, {
                        {{"receiver", "sendinline"_n}, {"act_name", "send"_n}},
                        {{"receiver", config::system_account_name}, {"act_name", "reqauth"_n}}
                        } );

   produce_blocks();

   action approve_act = get_action("eosio.msig"_n, "approve"_n, {}, mvo()
                                    ("proposer", "bob")
                                    ("proposal_name", "first")
                                    ("level", permission_level{"sendinline"_n, config::active_name})
   );

   transaction trx = reqauth( "alice"_n, {permission_level{"alice"_n, "perm"_n}}, abi_serializer_max_time );

   base_tester::push_action( "eosio.msig"_n, "propose"_n, "bob"_n, mvo()
                              ("proposer", "bob")
                              ("proposal_name", "first")
                              ("trx", trx)
                              ("requested", std::vector<permission_level>{{ "sendinline"_n, config::active_name}})
   );
   produce_blocks();

   base_tester::push_action( "sendinline"_n, "send"_n, "bob"_n, mvo()
                              ("contract", "eosio.msig")
                              ("action_name", "approve")
                              ("auths", std::vector<permission_level>{{"sendinline"_n, config::active_name}})
                              ("payload", approve_act.data)
   );
   produce_blocks();

   trace = base_tester::push_action( "eosio.msig"_n, "exec"_n, "bob"_n, mvo()
                                          ("proposer", "bob")
                                          ("proposal_name", "first")
                                          ("executer", "bob")
   );

   check_traces( trace, {
                        {{"receiver", "eosio.msig"_n}, {"act_name", "exec"_n}},
                        {{"receiver", config::system_account_name}, {"act_name", "reqauth"_n}}
                        } );
   
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( packed_trx_matches_node_packing, eosio_msig_tester ) try {
   setup_packer();
   for( size_t num_actions : { 0, 1, 3 } ) {
      for( size_t data_size : { 0, 127, 128, 16383, 16384 } ) {
         auto trx = packer_trx( num_actions, data_size );
         trx.max_net_usage_words = 0xffffffffu;
         BOOST_REQUIRE( pack_trx( trx ) == fc::raw::pack( trx ) );
      }
   }
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( propose_packed_trx_canonical, eosio_msig_tester ) try {
   setup_packer();
   const permission_level level{ packer, config::active_name };
   uint64_t n = 0;
   for( uint32_t max_net : { 0u, 0x7fu, 0x80u, 0x3fffu, 0x4000u, 0x1fffffu, 0x200000u, 0xfffffffu, 0x10000000u, 0xffffffffu } ) {
      for( size_t num_actions : { 1, 3 } ) {
         for( size_t data_size : { 0, 127, 128, 16383, 16384 } ) {
            auto trx = packer_trx( num_actions, data_size );
            trx.max_net_usage_words = max_net;
            trx.ref_block_num = 0x8080;
            trx.ref_block_prefix = 0x80808080u;
            trx.max_cpu_usage_ms = 0x80;
            const auto packed = fc::raw::pack( trx );
            const name proposal_name = numbered_name( n++ );
            propose_packed( proposal_name, { level }, packed );
            approve_packed( proposal_name, { level } );
            require_sent_actions( exec_packed( proposal_name ), packed );
            produce_block();
         }
      }
   }
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( propose_packed_trx_extensions, eosio_msig_tester ) try {
   setup_packer();
   const permission_level level{ packer, config::active_name };
   uint64_t n = 0;
   for( size_t num_extensions : { 1, 3 } ) {
      for( size_t data_size : { 0, 1, 127, 128, 70000 } ) {
         auto trx = packer_trx( 2, 10 );
         for( size_t i = 0; i < num_extensions; ++i )
            trx.transaction_extensions.emplace_back( uint16_t(0x8000 + i), bytes( data_size, char(0x80 + i) ) );
         const auto packed = fc::raw::pack( trx );
         const name proposal_name = numbered_name( n++ );
         propose_packed( proposal_name, { level }, packed );
         approve_packed( proposal_name, { level } );
         require_sent_actions( exec_packed( proposal_name ), packed );

         auto padded = packed;
         padded.push_back( 0 );
         BOOST_REQUIRE_EXCEPTION( propose_packed( numbered_name( n++ ), { level }, padded ),
                                  eosio_assert_message_exception,
                                  eosio_assert_message_is("transaction is not canonically serialized")
         );
         produce_block();
      }
   }
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( propose_packed_trx_padded_varuint, eosio_msig_tester ) try {
   setup_packer();
   const permission_level level{ packer, config::active_name };
   const auto trx = packer_trx( 2, 200 );
   int num_varuints = 0;
   pack_trx( trx, -1, 0, &num_varuints );
   BOOST_REQUIRE_EQUAL( num_varuints, 9 );

   uint64_t n = 0;
   for( int index = 0; index < num_varuints; ++index ) {
      for( size_t pad : { 1, 2, 3, 4, 5, 9, 40 } ) {
         const auto packed = pack_trx( trx, index, pad );
         BOOST_REQUIRE( !is_canonical( packed ) );
         BOOST_REQUIRE_EXCEPTION( propose_packed( numbered_name( n++ ), { level }, packed ),
                                  eosio_assert_message_exception,
                                  eosio_assert_message_is("transaction is not canonically serialized")
         );
      }
      produce_block();
   }
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( propose_packed_trx_unused_varuint_bits, eosio_msig_tester ) try {
   setup_packer();
   const permission_level level{ packer, config::active_name };
   auto trx = packer_trx();
   trx.max_net_usage_words = 0xffffffffu;
   auto packed = fc::raw::pack( trx );
   BOOST_REQUIRE_EQUAL( uint8_t(packed[14]), 0x0f );

   uint64_t n = 0;
   for( uint8_t last : { 0x1f, 0x2f, 0x4f, 0x7f } ) {
      packed[14] = char(last);
      BOOST_REQUIRE_EXCEPTION( propose_packed( numbered_name( n++ ), { level }, packed ),
                               eosio_assert_message_exception,
                               eosio_assert_message_is("transaction is not canonically serialized")
      );
   }
   packed[14] = 0x0f;
   propose_packed( numbered_name( n++ ), { level }, packed );
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( propose_packed_trx_wrong_length, eosio_msig_tester ) try {
   setup_packer();
   const permission_level level{ packer, config::active_name };
   const auto packed = fc::raw::pack( packer_trx( 2, 50 ) );

   uint64_t n = 0;
   for( size_t extra : { 1, 2, 8, 200 } ) {
      for( char fill : { '\0', '\x01', '\x80', '\xff' } ) {
         auto longer = packed;
         longer.insert( longer.end(), extra, fill );
         BOOST_REQUIRE_EXCEPTION( propose_packed( numbered_name( n++ ), { level }, longer ),
                                  eosio_assert_message_exception,
                                  eosio_assert_message_is("transaction is not canonically serialized")
         );
      }
   }
   for( size_t size = 0; size < packed.size(); ++size ) {
      const std::vector<char> shorter( packed.begin(), packed.begin() + size );
      BOOST_REQUIRE_THROW( propose_packed( numbered_name( n++ ), { level }, shorter ), fc::exception );
      if( size % 20 == 0 ) produce_block();
   }
   propose_packed( numbered_name( n++ ), { level }, packed );
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( propose_packed_trx_nested, eosio_msig_tester ) try {
   setup_packer();
   const permission_level level{ packer, packer };
   const action outer( vector<permission_level>{ level }, packer, packer, bytes{} );
   const action inner( vector<permission_level>{{ "alice"_n, config::active_name }}, config::system_account_name, "reqauth"_n,
                       fc::raw::pack( "alice"_n ) );
   const auto packed = nested_trx( outer, inner );

   const auto authorized = fc::raw::unpack<transaction>( packed );
   BOOST_REQUIRE_EQUAL( authorized.actions.size(), 1u );
   BOOST_REQUIRE_EQUAL( authorized.actions[0].account, packer );
   BOOST_REQUIRE( authorized.actions[0].authorization == vector<permission_level>{ level } );
   BOOST_REQUIRE( !is_canonical( packed ) );

   BOOST_REQUIRE_EXCEPTION( propose_packed( "nested"_n, { level }, packed ),
                            eosio_assert_message_exception,
                            eosio_assert_message_is("transaction is not canonically serialized")
   );
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( exec_packed_trx_nested_from_old_proposal, eosio_msig_tester ) try {
   setup_packer();
   const permission_level level{ packer, packer };
   const action outer( vector<permission_level>{ level }, packer, packer, bytes{} );
   const action inner( vector<permission_level>{{ "alice"_n, config::active_name }}, config::system_account_name, "reqauth"_n,
                       fc::raw::pack( "alice"_n ) );

   set_code( "eosio.msig"_n, contracts::util::msig_wasm_old() );
   set_abi( "eosio.msig"_n, contracts::util::msig_abi_old().data() );
   produce_blocks();

   propose_packed( "nested"_n, { level }, nested_trx( outer, inner ) );

   set_code( "eosio.msig"_n, contracts::msig_wasm() );
   set_abi( "eosio.msig"_n, contracts::msig_abi().data() );
   produce_blocks();

   approve_packed( "nested"_n, { level } );
   BOOST_REQUIRE_EXCEPTION( exec_packed( "nested"_n ),
                            eosio_assert_message_exception,
                            eosio_assert_message_is("transaction is not canonically serialized")
   );

   push_action( packer, "cancel"_n, mvo()
                  ("proposer",      packer)
                  ("proposal_name", "nested")
                  ("canceler",      packer)
   );
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( propose_packed_trx_large, eosio_msig_tester ) try {
   setup_packer();
   const permission_level level{ packer, config::active_name };
   uint64_t n = 0;
   for( size_t data_size : { 1000, 100000, 400000 } ) {
      const auto packed = fc::raw::pack( packer_trx( 1, data_size ) );
      const name proposal_name = numbered_name( n++ );
      const auto propose_trace = propose_packed( proposal_name, { level }, packed );
      approve_packed( proposal_name, { level } );
      const auto exec_trace = exec_packed( proposal_name );
      require_sent_actions( exec_trace, packed );
      BOOST_TEST_MESSAGE( "size " << packed.size() << " propose us " << propose_trace->elapsed.count()
                          << " exec us " << exec_trace->elapsed.count() );
      produce_block();
   }
} FC_LOG_AND_RETHROW()

namespace {
   std::vector<char> mutate_packed_trx( const std::vector<char>& base, std::mt19937& rng ) {
      auto out = base;
      auto pick = [&]( size_t bound ) { return std::uniform_int_distribution<size_t>( 0, bound - 1 )( rng ); };
      const size_t rounds = 1 + pick( 3 );
      for( size_t r = 0; r < rounds; ++r ) {
         switch( pick( 7 ) ) {
            case 0: out[pick( out.size() )] = char( pick( 256 ) ); break;
            case 1: out[pick( out.size() )] ^= char( 1u << pick( 8 ) ); break;
            case 2: out.insert( out.begin() + pick( out.size() + 1 ), char( pick( 256 ) ) ); break;
            case 3: out.insert( out.begin() + pick( out.size() + 1 ), 1 + pick( 6 ), '\x80' ); break;
            case 4: if( out.size() > 1 ) out.erase( out.begin() + pick( out.size() ) ); break;
            case 5: out.insert( out.end(), 1 + pick( 4 ), char( pick( 256 ) ) ); break;
            case 6: out[pick( out.size() )] |= '\x80'; break;
         }
      }
      return out;
   }
}

BOOST_FIXTURE_TEST_CASE( propose_packed_trx_random, eosio_msig_tester ) try {
   setup_packer();
   const permission_level active{ packer, config::active_name };
   const vector<permission_level> requested{ active, permission_level{ packer, packer } };

   std::mt19937 rng( 20261110 );
   size_t accepted = 0, executed = 0, not_canonical = 0, other = 0;
   for( uint64_t n = 0; n < 3000; ++n ) {
      const auto base = fc::raw::pack( packer_trx( 1 + n % 3, n % 7 ) );
      const auto packed = ( n % 10 == 0 ) ? base : mutate_packed_trx( base, rng );
      const name proposal_name = numbered_name( n );
      const bool canonical = is_canonical( packed );

      bool ok = false;
      try {
         propose_packed( proposal_name, requested, packed );
         ok = true;
      } catch( const eosio_assert_message_exception& e ) {
         if( eosio_assert_message_is("transaction is not canonically serialized")( e ) ) ++not_canonical; else ++other;
      } catch( const fc::exception& ) {
         ++other;
      }

      if( ok ) {
         ++accepted;
         BOOST_REQUIRE( canonical );
         approve_packed( proposal_name, requested );
         try {
            auto trace = exec_packed( proposal_name );
            require_sent_actions( trace, packed );
            ++executed;
         } catch( const fc::exception& ) {}
      } else if( canonical ) {
         const auto trx = fc::raw::unpack<transaction>( packed );
         bool expect_accept = trx.expiration >= time_point_sec( control->pending_block_time() ) && trx.context_free_actions.empty()
                              && trx.delay_sec.value == 0;
         for( const auto& act : trx.actions )
            expect_accept = expect_accept && act.authorization == vector<permission_level>{ active };
         BOOST_REQUIRE( !expect_accept );
      }
      if( n % 25 == 24 ) produce_block();
   }
   BOOST_TEST_MESSAGE( "accepted " << accepted << " executed " << executed << " not canonical " << not_canonical << " other " << other );
   BOOST_REQUIRE_GT( accepted, 300u );
   BOOST_REQUIRE_GT( executed, 300u );
   BOOST_REQUIRE_GT( not_canonical, 300u );
} FC_LOG_AND_RETHROW()

BOOST_FIXTURE_TEST_CASE( exec_packed_trx_random_from_old_proposals, eosio_msig_tester ) try {
   setup_packer();
   const permission_level active{ packer, config::active_name };
   const vector<permission_level> requested{ active, permission_level{ packer, packer } };

   set_code( "eosio.msig"_n, contracts::util::msig_wasm_old() );
   set_abi( "eosio.msig"_n, contracts::util::msig_abi_old().data() );
   produce_blocks();

   std::mt19937 rng( 20261111 );
   std::vector<std::pair<name, std::vector<char>>> stored;
   for( uint64_t n = 0; n < 1500; ++n ) {
      const auto base = fc::raw::pack( packer_trx( 1 + n % 3, n % 7 ) );
      const auto packed = ( n % 10 == 0 ) ? base : mutate_packed_trx( base, rng );
      const name proposal_name = numbered_name( n );
      try {
         propose_packed( proposal_name, requested, packed );
         stored.emplace_back( proposal_name, packed );
      } catch( const fc::exception& ) {}
      if( n % 25 == 24 ) produce_block();
   }
   {
      const permission_level level{ packer, packer };
      const action outer( vector<permission_level>{ level }, packer, packer, bytes{} );
      for( uint64_t n = 0; n < 20; ++n ) {
         const action inner( vector<permission_level>{{ "alice"_n, config::active_name }}, config::system_account_name, "reqauth"_n,
                             fc::raw::pack( "alice"_n ) );
         auto packed = nested_trx( outer, inner );
         packed.insert( packed.end(), n, '\0' );
         const name proposal_name = numbered_name( 100000 + n );
         propose_packed( proposal_name, requested, packed );
         stored.emplace_back( proposal_name, packed );
      }
   }

   set_code( "eosio.msig"_n, contracts::msig_wasm() );
   set_abi( "eosio.msig"_n, contracts::msig_abi().data() );
   produce_blocks();

   size_t executed = 0, not_canonical = 0, stored_not_canonical = 0;
   for( size_t i = 0; i < stored.size(); ++i ) {
      const auto& [proposal_name, packed] = stored[i];
      const bool canonical = is_canonical( packed );
      if( !canonical ) ++stored_not_canonical;
      try {
         approve_packed( proposal_name, requested );
         auto trace = exec_packed( proposal_name );
         BOOST_REQUIRE( canonical );
         require_sent_actions( trace, packed );
         ++executed;
      } catch( const eosio_assert_message_exception& e ) {
         if( eosio_assert_message_is("transaction is not canonically serialized")( e ) ) ++not_canonical;
         BOOST_REQUIRE( !canonical || !eosio_assert_message_is("transaction is not canonically serialized")( e ) );
      } catch( const fc::exception& ) {}
      if( i % 25 == 24 ) produce_block();
   }
   BOOST_TEST_MESSAGE( "stored " << stored.size() << " stored not canonical " << stored_not_canonical
                       << " executed " << executed << " not canonical " << not_canonical );
   BOOST_REQUIRE_GT( executed, 100u );
   BOOST_REQUIRE_GT( stored_not_canonical, 20u );
   BOOST_REQUIRE_GT( not_canonical, 20u );
} FC_LOG_AND_RETHROW()

BOOST_AUTO_TEST_SUITE_END()