#ifndef RECIPES_H
#define RECIPES_H

#include "types.h"

bool recipes_init(RecipeBook *book);
void recipes_free(RecipeBook *book);

/* Load recipes from CSV */
bool recipes_load_csv(RecipeBook *book, const char *path);

/* Resolve all recipe ingredients via Inventory's FNV-1a Hash Table and mark validity */
void recipes_validate_against_inventory(RecipeBook *book, Inventory *inv);

/* Category string helpers */
const char *recipe_category_str(RecipeCategory cat);

#endif /* RECIPES_H */
