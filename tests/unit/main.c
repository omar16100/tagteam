/* main.c: the unit test runner. Add each new suite to the list below. */
#include "t.h"

int t_checks = 0;
int t_failures = 0;
const char *t_current = "";

void suite_str(void);
void suite_arena(void);
void suite_cli(void);
void suite_config(void);
void suite_lines(void);
void suite_spawn(void);
void suite_scrub(void);
void suite_claude(void);
void suite_policy(void);

int main(void) {
    suite_str();
    suite_arena();
    suite_cli();
    suite_config();
    suite_lines();
    suite_spawn();
    suite_scrub();
    suite_claude();
    suite_policy();
    printf("%d checks, %d failures\n", t_checks, t_failures);
    return t_failures == 0 ? 0 : 1;
}
