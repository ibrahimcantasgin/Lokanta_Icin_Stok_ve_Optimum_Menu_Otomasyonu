#include "recipes.h"
#include "hash_table.h"

#include <stdio.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static void trim_ws(char *s) {
    if (!s) {
        return;
    }
    size_t len = strlen(s);
    while (len > 0 &&
           (s[len - 1] == '\n' || s[len - 1] == '\r' || s[len - 1] == ' ' || s[len - 1] == '\t')) {
        s[--len] = '\0';
    }
    size_t start = 0;
    while (s[start] == ' ' || s[start] == '\t') {
        start++;
    }
    if (start > 0) {
        memmove(s, s + start, len - start + 1);
    }
}

bool recipes_init(RecipeBook *book) {
    if (!book) {
        return false;
    }
    memset(book, 0, sizeof(RecipeBook));
    book->cap = 32;
    book->recipes = (Recipe *)calloc(book->cap, sizeof(Recipe));
    if (!book->recipes) {
        book->cap = 0;
        return false;
    }
    return true;
}

void recipes_free(RecipeBook *book) {
    if (!book) {
        return;
    }
    free(book->recipes);
    book->recipes = NULL;
    book->count = 0;
    book->cap = 0;
}

static bool parse_category(const char *str, RecipeCategory *out_cat) {
    if (strcmp(str, "CORBA") == 0) {
        *out_cat = CAT_SOUP;
        return true;
    }
    if (strcmp(str, "ANA") == 0) {
        *out_cat = CAT_MAIN;
        return true;
    }
    if (strcmp(str, "YAN") == 0) {
        *out_cat = CAT_SIDE;
        return true;
    }
    return false;
}

const char *recipe_category_str(RecipeCategory cat) {
    switch (cat) {
    case CAT_SOUP:
        return "CORBA";
    case CAT_MAIN:
        return "ANA";
    case CAT_SIDE:
        return "YAN";
    default:
        return "BILINMIYOR";
    }
}

bool recipes_load_csv(RecipeBook *book, const char *path) {
    if (!book || !path) {
        return false;
    }
    recipes_free(book);
    if (!recipes_init(book)) {
        return false;
    }
    safe_copy_str(book->recipe_csv_path, MAX_PATH_LEN, path);

    FILE *fp = fopen(path, "r");
    if (!fp) {
        return false;
    }

    char line[1024];
    bool is_header = true;
    while (fgets(line, sizeof(line), fp) != NULL) {
        trim_ws(line);
        if (line[0] == '\0') {
            continue;
        }
        if (is_header) {
            is_header = false;
            if (strncmp(line, "tarif_id", 8) == 0) {
                continue;
            }
        }

        /* Split first 3 commas: tarif_id,kategori,tarif_adi,malzemeler */
        char *fields[4];
        int f = 0;
        char *p = line;
        fields[f++] = p;
        while (*p != '\0' && f < 4) {
            if (*p == ',') {
                *p = '\0';
                fields[f++] = p + 1;
            }
            p++;
        }
        if (f != 4) {
            goto bad_row;
        }
        for (int i = 0; i < 4; i++) {
            trim_ws(fields[i]);
        }

        RecipeCategory cat;
        if (!parse_category(fields[1], &cat)) {
            goto bad_row;
        }

        if (book->count >= book->cap) {
            size_t new_cap = (book->cap == 0) ? 32 : book->cap * 2;
            Recipe *grown = (Recipe *)realloc(book->recipes, new_cap * sizeof(Recipe));
            if (!grown) {
                fclose(fp);
                return false;
            }
            book->recipes = grown;
            book->cap = new_cap;
        }

        Recipe *r = &book->recipes[book->count];
        memset(r, 0, sizeof(Recipe));
        safe_copy_str(r->id, MAX_RECIPE_ID_LEN, fields[0]);
        r->category = cat;
        safe_copy_str(r->name, MAX_RECIPE_NAME_LEN, fields[2]);
        r->item_count = 0;
        r->is_valid = false;

        /* Aynı malzeme iki kez geçerse toplam talebi tek kalemde denetle. */
        char *tok = fields[3];
        if (!*fields[0] || strlen(fields[0]) >= MAX_RECIPE_ID_LEN || !*fields[2] ||
            strlen(fields[2]) >= MAX_RECIPE_NAME_LEN || !*tok) {
            goto bad_row;
        }
        while (tok && *tok) {
            char *semi = strchr(tok, ';');
            if (semi) {
                *semi = '\0';
            }
            char *colon = strchr(tok, ':');
            if (!colon) {
                goto bad_row;
            }
            *colon = '\0';
            trim_ws(tok);
            trim_ws(colon + 1);
            char *end;
            long q = strtol(colon + 1, &end, 10);
            if (!*tok || strlen(tok) >= MAX_CODE_LEN || *end || q <= 0 || q >= INT_MAX) {
                goto bad_row;
            }
            size_t j = 0;
            while (j < r->item_count && strcmp(r->items[j].code, tok)) {
                ++j;
            }
            if (j == MAX_RECIPE_ING || r->items[j].qty > INT_MAX - q) {
                goto bad_row;
            }
            if (j == r->item_count) {
                safe_copy_str(r->items[j].code, MAX_CODE_LEN, tok);
                r->items[j].ing_idx = -1;
                r->item_count++;
            }
            r->items[j].qty += (int)q;
            tok = semi ? semi + 1 : NULL;
        }
        book->count++;
    }

    if (!book->count || ferror(fp)) {
        goto bad_row;
    }
    fclose(fp);
    return true;
bad_row:
    fclose(fp);
    return false;
}

void recipes_validate_against_inventory(RecipeBook *book, Inventory *inv) {
    if (!book || !inv) {
        return;
    }

    for (size_t i = 0; i < book->count; i++) {
        Recipe *r = &book->recipes[i];
        r->is_valid = true;
        r->invalid_reason[0] = '\0';

        for (size_t j = 0; j < r->item_count; j++) {
            RecipeIngredient *ri = &r->items[j];
            size_t ing_idx = 0;
            if (!ht_lookup(&inv->hash_table, ri->code, &ing_idx, NULL)) {
                ri->ing_idx = -1;
                if (r->is_valid) {
                    r->is_valid = false;
                    snprintf(r->invalid_reason, sizeof(r->invalid_reason), "Malzeme depoda yok (%s)",
                             ri->code);
                }
            } else {
                ri->ing_idx = (int)ing_idx;
                const IngredientEntry *ing = &inv->ingredients[ing_idx];
                if (ing->total_usable_qty < ri->qty) {
                    if (r->is_valid) {
                        r->is_valid = false;
                        if (ing->total_usable_qty == 0) {
                            snprintf(r->invalid_reason, sizeof(r->invalid_reason),
                                     "Ürün tükendi veya süresi geçti (%s)", ri->code);
                        } else {
                            snprintf(r->invalid_reason, sizeof(r->invalid_reason),
                                     "Yetersiz stok (%s: %d/%d %s)", ri->code, ing->total_usable_qty,
                                     ri->qty, ing->unit);
                        }
                    }
                }
            }
        }
    }
}
