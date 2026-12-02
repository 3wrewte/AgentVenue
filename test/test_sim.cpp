#include "doctest.h"

#include <cmath>

#include "runner/sim_engine.hpp"

using namespace av;

namespace {
void configure(SimEngine& e, uint64_t ticks, size_t agents, uint64_t seed) {
    e.cfg.record = false;
    e.cfg.ticks = ticks;
    e.cfg.noise_agents = agents;
    e.cfg.seed = seed;
    e.cfg.market_delay = 1;
    e.cfg.threads = 1;
    e.cfg.out_dir = "build/sim-test";
}
} // namespace

TEST_CASE("venue view carries all snapshot levels") {
    TickEvent t{};
    t.bid_price = {100, 99, 98, 97, 96};
    t.bid_qty   = {10, 20, 30, 40, 50};
    t.ask_price = {101, 102, 103, 104, 105};
    t.ask_qty   = {11, 21, 31, 41, 51};
    t.last_price = 100;
    t.last_qty = 7;
    t.trade_count = 3;
    t.total_volume = 21;

    const VenueView v = build_venue_view(t, 1);
    CHECK(v.bid_price == 100);
    CHECK(v.ask_price == 101);
    CHECK(v.bid_qty == 10);
    CHECK(v.ask_qty == 11);
    for (size_t i = 0; i < DEPTH; ++i) {
        CHECK(v.bids[i].price == t.bid_price[i]);
        CHECK(v.bids[i].qty == t.bid_qty[i]);
        CHECK(v.asks[i].price == t.ask_price[i]);
        CHECK(v.asks[i].qty == t.ask_qty[i]);
    }
    CHECK(v.trade_count == 3);
    CHECK(v.total_volume == 21);
}

TEST_CASE("simulation is deterministic for a fixed seed") {
    SimEngine a;
    configure(a, 200, 20, 7);
    a.setup();
    a.run();

    SimEngine b;
    configure(b, 200, 20, 7);
    b.setup();
    b.run();

    CHECK(a.real.stats.trade_count == b.real.stats.trade_count);
    CHECK(a.real.stats.total_volume == b.real.stats.total_volume);
    REQUIRE(a.agents.size() == b.agents.size());
    for (size_t i = 0; i < a.agents.size(); ++i) {
        CHECK(a.agents[i]->portfolio_in.venues[0].position ==
              b.agents[i]->portfolio_in.venues[0].position);
        CHECK(a.agents[i]->portfolio_in.venues[0].cash ==
              b.agents[i]->portfolio_in.venues[0].cash);
    }
}

TEST_CASE("random traders generate trades") {
    SimEngine e;
    configure(e, 500, 40, 42);
    e.setup();
    e.run();

    CHECK(e.real.stats.trade_count > 0);
    CHECK(e.real.stats.total_volume > 0);
}

TEST_CASE("mm-arb scenario sets up roles, accounts and PnL classes") {
    SimEngine e;
    e.cfg.record  = false;
    e.cfg.ticks   = 100;
    e.cfg.seed    = 5;
    e.cfg.threads = 1;
    e.cfg.out_dir = "build/sim-test";
    e.cfg.scenario = Scenario::MmArb;

    MmArbConfig& m = e.cfg.mm_arb;
    m.n_mm    = 4;
    m.n_arb   = 3;
    m.n_noise = 10;
    m.cash    = 1'000'000;
    m.base    = 100;
    m.latency = 2;
    m.p1      = 2;
    m.p2      = 1;

    e.setup();

    REQUIRE(e.agents.size() == 31);
    CHECK(e.cfg.market_delay == 2);

    size_t n0 = 0, n1 = 0, n2 = 0;
    for (const AgentBase* a : e.agents) {
        if (a->class_id == 0) ++n0;
        else if (a->class_id == 1) ++n1;
        else if (a->class_id == 2) ++n2;
    }
    CHECK(n0 == 20);
    CHECK(n1 == 8);
    CHECK(n2 == 3);

    for (const AgentBase* a : e.agents) {
        if (a->class_id == 0) {
            CHECK_FALSE(a->account_cfg.cash.has_value());
            CHECK_FALSE(a->account_cfg.base.has_value());
        } else {
            REQUIRE(a->account_cfg.cash.has_value());
            REQUIRE(a->account_cfg.base.has_value());
            // The arb's total C/B is split across the two venues.
            if (a->class_id == 2) {
                CHECK(*a->account_cfg.cash == 500'000);
                CHECK(*a->account_cfg.base == 50);
            } else {
                CHECK(*a->account_cfg.cash == 1'000'000);
                CHECK(*a->account_cfg.base == 100);
            }
            REQUIRE(a->account_cfg.position_limit.has_value());
            CHECK(*a->account_cfg.position_limit == 200);
        }
    }

    CHECK(e.real.checker.states.size() == 31);

    e.run();

    const SimEngine::PnLSummary mm    = e.pnl_of_class(1);
    const SimEngine::PnLSummary arb   = e.pnl_of_class(2);
    const SimEngine::PnLSummary noise = e.pnl_of_class(0);
    CHECK(mm.n == 8);
    CHECK(arb.n == 3);
    CHECK(noise.n == 20);

    // After cross-venue settlement the per-venue marks are not conserved;
    // the common asset mark is.
    const double common = 0.5 * (e.real_mark() + e.ref_mark());
    const double real_check =
        e.pnl_of_class(1, -1, common).total +
        e.pnl_of_class(2, -1, common).total +
        e.pnl_of_class(0, -1, common).total;
    CHECK(std::abs(real_check) < 1e-6);
}

TEST_CASE("mm-arb-cta scenario adds class-3 trend agents") {
    SimEngine e;
    e.cfg.record  = false;
    e.cfg.ticks   = 100;
    e.cfg.seed    = 5;
    e.cfg.threads = 1;
    e.cfg.out_dir = "build/sim-test";
    e.cfg.scenario = Scenario::MmArb;

    MmArbConfig& m = e.cfg.mm_arb;
    m.n_mm        = 4;
    m.n_arb       = 3;
    m.n_cta       = 2;
    m.n_noise     = 10;
    m.cash        = 1'000'000;
    m.base        = 100;
    m.latency     = 1;
    m.p1          = 2;
    m.p2          = 1;
    m.cta_entry_bps = 2.0;
    m.cta_entry_sigma_bps = 5.0;
    m.cta_lookback = 20;
    m.cta_lookback_sigma = 10;
    m.cta_contrarian_frac = 1.0;
    m.cta_lot     = 50;

    e.setup();

    REQUIRE(e.agents.size() == 35);
    size_t n3 = 0;
    double first_entry = 0.0;
    size_t first_lookback = 0;
    bool entry_diverse = false;
    bool lookback_diverse = false;
    for (const AgentBase* a : e.agents) {
        if (a->class_id != 3) continue;
        ++n3;
        CHECK(a->account_cfg.cash.has_value());
        CHECK(a->account_cfg.base.has_value());
        const auto* m = dynamic_cast<const MomentumStrategy*>(a);
        REQUIRE(m != nullptr);
        CHECK(m->cfg.signal_sign == -1);
        if (n3 == 1) {
            first_entry = m->cfg.entry_bps;
            first_lookback = m->cfg.lookback;
        } else {
            if (m->cfg.entry_bps != first_entry) entry_diverse = true;
            if (m->cfg.lookback != first_lookback) lookback_diverse = true;
        }
    }
    CHECK(n3 == 4);
    CHECK(entry_diverse);
    CHECK(lookback_diverse);

    e.run();
    CHECK(e.pnl_of_class(3).n == 4);
    const std::vector<double> cta_agents = e.agent_pnl_of_class(3);
    REQUIRE(cta_agents.size() == 4);
    double cta_sum = 0.0;
    for (double x : cta_agents) cta_sum += x;
    CHECK(std::abs(cta_sum - e.pnl_of_class(3).total) < 1e-6);

    const double common = 0.5 * (e.real_mark() + e.ref_mark());
    const double real_check =
        e.pnl_of_class(1, -1, common).total +
        e.pnl_of_class(2, -1, common).total +
        e.pnl_of_class(3, -1, common).total +
        e.pnl_of_class(0, -1, common).total;
    CHECK(std::abs(real_check) < 1e-6);
}

TEST_CASE("cross-venue settlement keeps the common-mark ledger balanced") {
    SimEngine e;
    e.cfg.record  = false;
    e.cfg.ticks   = 300;
    e.cfg.seed    = 3;
    e.cfg.threads = 1;
    e.cfg.out_dir = "build/sim-test";
    e.cfg.scenario = Scenario::MmArb;

    MmArbConfig& m = e.cfg.mm_arb;
    m.n_mm    = 5;
    m.n_arb   = 5;
    m.n_noise = 30;
    m.cash    = 20'000'000;
    m.base    = 1'000;
    m.latency = 1;
    m.p1      = 2;
    m.p2      = 1;
    m.arb_settle = true;

    e.setup();
    e.run();

    const double common = 0.5 * (e.real_mark() + e.ref_mark());
    const double real_check =
        e.pnl_of_class(1, -1, common).total +
        e.pnl_of_class(2, -1, common).total +
        e.pnl_of_class(0, -1, common).total;
    CHECK(std::abs(real_check) < 1e-6);

    for (const AgentBase* a : e.agents) {
        if (a->class_id != 2) continue;
        auto i0 = e.real.checker.states.find(a->account);
        auto i1 = e.ref.checker.states.find(a->account);
        REQUIRE(i0 != e.real.checker.states.end());
        REQUIRE(i1 != e.ref.checker.states.end());
        CHECK(i0->second.base.has_value());
        CHECK(i1->second.base.has_value());
        CHECK(*i0->second.base >= i0->second.base_locked);
        CHECK(*i1->second.base >= i1->second.base_locked);
    }
}
