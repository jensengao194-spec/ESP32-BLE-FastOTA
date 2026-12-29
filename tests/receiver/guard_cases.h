#pragma once
#include "../../examples/conditions/vehicle_guard.h"

static struct vehicle_snapshot vehicle;
static bool read_vehicle(enum fastota_checkpoint point, struct vehicle_snapshot *out) {
    assert(point == FASTOTA_ACTIVATE);
    *out = vehicle;
    return true;
}

static void test_vehicle(void) {
    struct vehicle_source src = {.max_age_us = 100, .read = read_vehicle};
    assert(vehicle_guard(FASTOTA_ACTIVATE, NULL) == FASTOTA_DENY_UNKNOWN);
    vehicle = (struct vehicle_snapshot){.oldest_age_us = 99, .stationary = true, .mode_allowed = true,
                                        .energy_ok = true, .idle = true, .fault_free = true};
    assert(vehicle_guard(FASTOTA_ACTIVATE, &src) == FASTOTA_ALLOW);
    vehicle.oldest_age_us = 100;
    assert(vehicle_guard(FASTOTA_ACTIVATE, &src) == FASTOTA_DENY_UNKNOWN);
    vehicle.oldest_age_us = -1;
    assert(vehicle_guard(FASTOTA_ACTIVATE, &src) == FASTOTA_DENY_UNKNOWN);
    vehicle.oldest_age_us = 0;
    vehicle.idle = false;
    assert(vehicle_guard(FASTOTA_ACTIVATE, &src) == FASTOTA_DENY_BUSY);
    vehicle.fault_free = false;
    assert(vehicle_guard(FASTOTA_ACTIVATE, &src) == FASTOTA_DENY_FAULT);
    vehicle.energy_ok = false;
    assert(vehicle_guard(FASTOTA_ACTIVATE, &src) == FASTOTA_DENY_POWER);
    vehicle.mode_allowed = false;
    assert(vehicle_guard(FASTOTA_ACTIVATE, &src) == FASTOTA_DENY_POWER_MODE);
    vehicle.stationary = false;
    assert(vehicle_guard(FASTOTA_ACTIVATE, &src) == FASTOTA_DENY_MOTION);
}

static enum fastota_decision decision[FASTOTA_REBOOT + 1];
static unsigned checks[FASTOTA_REBOOT + 1];
static bool drop_at_activate, expire_at_install, slow_entry;
static int revoke_during = -1;

static enum fastota_decision guard(enum fastota_checkpoint point, void *context) {
    assert(!in_callback && !isr && context == checks);
    ++checks[point];
    if (point == FASTOTA_ENTER && slow_entry)
        clock_us += 5000000;
    if ((int)point == revoke_during) {
        // Model a monitor task preempting a guard that already sampled ALLOW.
        revoke_during = -1;
        assert(decision[point] == FASTOTA_ALLOW);
        assert(fastota_revoke(fastota_guard_token(), FASTOTA_DENY_MOTION));
    }
    if (point == FASTOTA_INSTALL && expire_at_install)
        clock_us += 30000000;
    if (point == FASTOTA_ACTIVATE && drop_at_activate)
        disconnect(); /* model GAP racing the product task */
    return decision[point];
}

static void register_guard(void) {
    for (unsigned i = 0; i <= FASTOTA_REBOOT; ++i)
        decision[i] = FASTOTA_ALLOW;
    assert(!fastota_set_guard(NULL, NULL));
    isr = true;
    assert(!fastota_set_guard(guard, checks));
    isr = false;
    assert(fastota_set_guard(guard, checks));
    assert(!fastota_set_guard(guard, NULL));
}

static void guard_entry(void) {
    test_vehicle();
    entry_test = true;
    decision[FASTOTA_ENTER] = FASTOTA_DENY_MOTION;
    assert(!fastota_enter_fbl() && !restarts && !fastota_take_request());
    decision[FASTOTA_ENTER] = FASTOTA_ALLOW;
    assert(fastota_enter_fbl() && restarts == 1 && fastota_take_request());
    assert(checks[FASTOTA_ENTER] == 2);
    revoke_during = FASTOTA_ENTER;
    assert(!fastota_enter_fbl() && restarts == 1 && !fastota_take_request());
    assert(!fastota_guard_token());
    restarts = 0;
    entry_test = false;
}

static void guard_transfer(void) {
    assert(!fastota_set_guard(guard, checks));
    const uint8_t reasons[] = {0, 255, FASTOTA_DENY_UNKNOWN, FASTOTA_DENY_POWER_MODE,
                               FASTOTA_DENY_POWER, FASTOTA_DENY_BUSY, FASTOTA_DENY_FAULT};
    for (unsigned i = 0; i < sizeof reasons; ++i) {
        headers(480);
        approve();
        decision[FASTOTA_INSTALL] = (enum fastota_decision)reasons[i];
        expect_failure(i < 2 ? FASTOTA_DENY_UNKNOWN : reasons[i]);
        assert(!begins && !erased && !writes && !selections);
    }
    decision[FASTOTA_INSTALL] = FASTOTA_ALLOW;
    expire_at_install = true;
    headers(480);
    approve();
    expect_failure(3);
    assert(!begins && !writes);
    expire_at_install = false;

    headers(480);
    approve();
    fault = SLOW_BEGIN;
    expect_failure(3);
    assert(begins == 1 && aborts == 1 && !writes && !erased && !selections);

    write_small();
    decision[FASTOTA_ACTIVATE] = FASTOTA_DENY_POWER_MODE;
    assert(!command(3));
    expect_failure(FASTOTA_DENY_POWER_MODE);
    assert(!selections && ends == 1 && checks[FASTOTA_ACTIVATE] == 1);
    decision[FASTOTA_ACTIVATE] = FASTOTA_ALLOW;
    write_small();
    drop_at_activate = true;
    assert(!command(3));
    expect_failure(3);
    assert(!selections);
    drop_at_activate = false;

    unsigned n = checks[FASTOTA_INSTALL];
    write_small();
    assert(checks[FASTOTA_INSTALL] == n + 1);
    assert(!command(3));
    fastota_poll();
    check_status(FASTOTA_READY, 0);
    assert(boot != running && selections == 1 && checks[FASTOTA_ACTIVATE] == 3);
    decision[FASTOTA_REBOOT] = FASTOTA_DENY_MOTION;
    assert(!command(5));
    clock_us += 150000;
    fastota_poll();
    check_status(FASTOTA_READY, 0);
    assert(!restarts && checks[FASTOTA_REBOOT] == 1);
    decision[FASTOTA_REBOOT] = FASTOTA_ALLOW;
    clock_us += 999999;
    fastota_poll();
    assert(!restarts && checks[FASTOTA_REBOOT] == 1);
    ++clock_us;
    fastota_poll();
    assert(restarts == 1 && selections == 1 && checks[FASTOTA_REBOOT] == 2);
    puts("PASS product conditions, expired decision, disconnect, activation and deferred reboot");
}

static void guard_revoke(void) {
    assert(!fastota_guard_token() && !fastota_revoke(0, FASTOTA_DENY_POWER));
    headers(480);
    uint32_t old = fastota_guard_token();
    assert(old && !fastota_resume_reboot(old));
    isr = true;
    assert(!fastota_guard_token() && !fastota_revoke(old, FASTOTA_DENY_FAULT));
    isr = false;
    assert(fastota_revoke(old, (enum fastota_decision)255));
    check_status(FASTOTA_ERROR, FASTOTA_DENY_UNKNOWN);
    assert(!fastota_guard_token() && !fastota_approve(digest));
    headers(480); /* same connection, same image, new permission */
    assert(old != fastota_guard_token() && !fastota_revoke(old, FASTOTA_DENY_POWER));
    approve();
    revoke_during = FASTOTA_INSTALL;
    expect_failure(FASTOTA_DENY_MOTION);
    assert(!begins && !erased);

    begin(480);
    old = fastota_guard_token();
    assert(!packet(0, image, 240) && !packet(240, image + 240, 240));
    assert(fastota_revoke(old, FASTOTA_DENY_POWER_MODE));
    expect_failure(FASTOTA_DENY_POWER_MODE);
    assert(!writes && !selections && !checks[FASTOTA_ACTIVATE]);
    write_small(); /* same numeric GAP handle after reconnect */
    assert(!fastota_revoke(old, FASTOTA_DENY_FAULT));
    revoke_during = FASTOTA_ACTIVATE;
    assert(!command(3));
    expect_failure(FASTOTA_DENY_MOTION);
    assert(!selections);

    write_small();
    fault = REVOKE_BAD_SELECT;
    assert(!command(3));
    expect_failure(8);
    assert(!fastota_guard_token());
    write_small();
    old = fastota_guard_token();
    if (running)
        fault = REVOKE_SELECT;
    assert(!command(3));
    fastota_poll();
    check_status(FASTOTA_READY, 0);
    assert(selections == 2 && boot != running && !command(5));
    clock_us += 150000;
    if (!running)
        revoke_during = FASTOTA_REBOOT; /* failed selection must not leak its hold */
    fastota_poll();
    unsigned sampled = running ? 0 : 1;
    assert(!restarts && checks[FASTOTA_REBOOT] == sampled);
    assert(!fastota_resume_reboot(old));
    uint32_t hold = fastota_guard_token();
    assert(hold && hold != old);
    assert(fastota_revoke(hold, FASTOTA_DENY_BUSY));
    assert(!fastota_resume_reboot(hold)); /* a second event beats a pending release */
    disconnect();
    clock_us += 10000000;
    fastota_poll();
    check_status(FASTOTA_READY, 0);
    assert(!restarts && checks[FASTOTA_REBOOT] == sampled);
    hold = fastota_guard_token();
    isr = true;
    assert(!fastota_resume_reboot(hold));
    isr = false;
    assert(fastota_resume_reboot(hold) && !fastota_resume_reboot(hold));
    decision[FASTOTA_REBOOT] = FASTOTA_DENY_FAULT;
    fastota_poll();
    assert(!restarts && checks[FASTOTA_REBOOT] == sampled + 1);
    decision[FASTOTA_REBOOT] = FASTOTA_ALLOW;
    clock_us += 1000000;
    fastota_poll();
    assert(restarts == 1 && !fastota_guard_token() && !fastota_revoke(hold, FASTOTA_DENY_POWER));
    puts(running ? "PASS revoke during selection, held READY and fresh local release" :
                   "PASS revoke during reboot guard, held READY and fresh local release");
}
