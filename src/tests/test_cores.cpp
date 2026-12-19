/* PC test of common/cores.h, the rule for which core each task is made on. */
#include <stdio.h>
#include "cores.h"
#include "test_util.h"

static const char *const ROLE[CORE_ROLES] = { "line rx", "line tx", "node", "console", "usb tx", "network" };

static bool is_line(int role)
{
    return role == CORE_ROLE_LINE_RX || role == CORE_ROLE_LINE_TX || role == CORE_ROLE_NODE;
}

int main(void)
{
    printf("[cores]\n");
    for (int role = 0; role < CORE_ROLES; role++)
    {
        /* One core: everything on core 0, whatever the setting (and a bad one). */
        for (int mode = -2; mode <= CORES_MODES + 1; mode++)
        {
            CHECK_EQ(cores_pick(mode, role, 1), 0);
            CHECK_EQ(cores_pick(mode, role, 0), 0);
        }
        /* Two cores. */
        CHECK_EQ(cores_pick(CORES_FLOAT, role, 2), CORE_ANY);
        CHECK_EQ(cores_pick(CORES_LINE1, role, 2), is_line(role) ? 1 : 0);
        CHECK_EQ(cores_pick(CORES_LINE0, role, 2), is_line(role) ? 0 : 1);
        /* A value that is not a setting (a newer firmware's, or damaged) means FLOAT. */
        CHECK_EQ(cores_pick(-1, role, 2), CORE_ANY);
        CHECK_EQ(cores_pick(CORES_MODES, role, 2), CORE_ANY);
        CHECK_EQ(cores_pick(200, role, 2), CORE_ANY);
        /* Whatever the setting, the line tasks never share a core with the network ones. */
        for (int mode = CORES_LINE1; mode <= CORES_LINE0; mode++)
        {
            CHECK(cores_pick(mode, CORE_ROLE_LINE_RX, 2) != cores_pick(mode, CORE_ROLE_NETWORK, 2));
        }
        (void)ROLE[role];
    }
    /* The three line tasks stay together: the node must share a core with the line it serves. */
    for (int mode = CORES_LINE1; mode <= CORES_LINE0; mode++)
    {
        CHECK_EQ(cores_pick(mode, CORE_ROLE_LINE_RX, 2), cores_pick(mode, CORE_ROLE_LINE_TX, 2));
        CHECK_EQ(cores_pick(mode, CORE_ROLE_LINE_RX, 2), cores_pick(mode, CORE_ROLE_NODE, 2));
    }
    /* Names: every setting has one, parse is the inverse, any case, nothing else parses. */
    for (int m = 0; m < CORES_MODES; m++)
    {
        CHECK_EQ(cores_parse(cores_name(m)), m);
    }
    CHECK_EQ(cores_parse("line1"), CORES_LINE1);
    CHECK_EQ(cores_parse("Float"), CORES_FLOAT);
    CHECK_EQ(cores_parse(""), -1);
    CHECK_EQ(cores_parse("LINE"), -1);
    CHECK_EQ(cores_parse("LINE1 "), -1);
    CHECK_EQ(cores_parse("DEFAULT"), -1);   /* DEFAULT is the command's word, not a setting */
    CHECK_EQ(cores_parse(NULL), -1);
    CHECK_EQ(strcmp(cores_name(7), "?"), 0);
    TEST_DONE();
}
