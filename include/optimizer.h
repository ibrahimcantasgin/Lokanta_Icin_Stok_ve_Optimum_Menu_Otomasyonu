#ifndef OPTIMIZER_H
#define OPTIMIZER_H

#include "types.h"

/* 1. Greedy menu optimizer */
MenuResult optimize_menu_greedy(const Inventory *inv, const RecipeBook *book);

/* 2. Backtracking menu optimizer (exact global optimum with stock feasibility pruning) */
MenuResult optimize_menu_backtracking(const Inventory *inv, const RecipeBook *book);

/* 3. Branch and Bound menu optimizer (exact global optimum with admissible upper-bound + stock pruning)
 */
MenuResult optimize_menu_branch_and_bound(const Inventory *inv, const RecipeBook *book);

/* Check if a full 3-dish menu is jointly feasible against current inventory */
bool menu_is_feasible(const Inventory *inv, const RecipeBook *book, int soup_idx, int main_idx,
                      int side_idx);

/* Commit (cook) a 3-dish menu using strict FEFO lot consumption (atomic: rejects if infeasible) */
bool menu_commit_cook(Inventory *inv, const RecipeBook *book, int soup_idx, int main_idx, int side_idx,
                      double *out_weighted_score, double *out_raw_priority_tl);

/* Pretty print comparison table of Greedy vs Backtracking vs Branch & Bound */
void optimizer_print_comparison(const RecipeBook *book, const MenuResult *greedy, const MenuResult *bt,
                                const MenuResult *bnb);

#endif /* OPTIMIZER_H */
