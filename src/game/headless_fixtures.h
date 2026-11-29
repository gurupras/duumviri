#ifndef GAME_HEADLESS_FIXTURES_H
#define GAME_HEADLESS_FIXTURES_H

/**
 * Sets up a loaded city so that the commands which need something rare apply: trade policies,
 * requests from the emperor and troops for a distant battle. Then executes those commands and
 * the building orders, along with ones that have to be refused. The city is changed directly
 * to set this up.
 * @param print whether to print what each command did
 * @return 1 if every command was applied or refused as expected, 0 otherwise
 */
int game_headless_fixtures_apply(int print);

#endif // GAME_HEADLESS_FIXTURES_H
