#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "benchmark.h"
#include "hash_table.h"
#include "inventory.h"
#include "optimizer.h"
#include "recipes.h"
#include "search.h"
#include "sorting.h"
#include "tests.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#include <wchar.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

typedef struct {
    Inventory inv;
    RecipeBook book;
    int scenario;
    bool dirty;
} App;
static const char *const seeds[] = {"data/stok.csv", "data/senaryo2_stok.csv"};
static const char *const recipes[] = {"data/tarifler.csv", "data/senaryo2_tarifler.csv"};
static const char *const saves[] = {"kayitlar/stok1.csv", "kayitlar/stok2.csv"};
static bool exists(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) {
        return false;
    }
    fclose(f);
    return true;
}
static void setup(void) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
    setvbuf(stdout, NULL, _IONBF, 0);
    if (exists(seeds[0]) || exists(seeds[1])) {
        return;
    }
#ifdef _WIN32
    wchar_t path[32768];
    DWORD size = GetModuleFileNameW(NULL, path, 32768);
    if (size > 0 && size < 32768) {
        wchar_t *p = wcsrchr(path, L'\\');
        if (p) {
            *p = 0;
            _wchdir(path);
        }
    }
#elif defined(__linux__)
    char path[4096];
    ssize_t len = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (len > 0) {
        path[len] = '\0';
        char *p = strrchr(path, '/');
        if (p) {
            *p = 0;
            if (chdir(path) != 0) {
                return;
            }
        }
    }
#endif
    if (!exists(seeds[0]) && exists("../data/stok.csv")) {
#ifdef _WIN32
        _wchdir(L"..");
#else
        if (chdir("..") != 0) {
            return;
        }
#endif
    }
}
static bool line(const char *prompt, char *out, size_t cap) {
    fputs(prompt, stdout);
    out[0] = 0;
    if (!fgets(out, (int)cap, stdin)) {
        return false;
    }
    size_t len = strcspn(out, "\r\n");
    if (len == cap - 1 && out[len] == 0) {
        int c = getchar();
        if (c != '\n' && c != EOF) {
            while (c != '\n' && c != EOF) {
                c = getchar();
            }
            out[0] = 0;
            puts("  Girdi çok uzun.");
            return false;
        }
    }
    out[len] = 0;
    return true;
}
static int number(const char *prompt, int fallback) {
    char buf[64], *end;
    if (!line(prompt, buf, sizeof(buf)) || !*buf) {
        return fallback;
    }
    errno = 0;
    long x = strtol(buf, &end, 10);
    return errno || *end || x <= INT_MIN || x >= INT_MAX ? INT_MIN : (int)x;
}
static bool yes(const char *prompt) {
    char buf[20];
    return line(prompt, buf, sizeof(buf)) && (buf[0] == 'e' || buf[0] == 'E');
}
static void destroy(App *app) {
    inv_free(&app->inv);
    recipes_free(&app->book);
}
static bool load(App *app, int scenario, bool original) {
    App next = {0};
    int i = scenario - 1;
    const char *stock = !original && exists(saves[i]) ? saves[i] : seeds[i];
    if (!inv_load_csv(&next.inv, stock, false) || !recipes_load_csv(&next.book, recipes[i])) {
        printf("\n  Veri okunamadı. %s ve %s dosyalarını kontrol edin.\n", stock, recipes[i]);
        destroy(&next);
        return false;
    }
    next.scenario = scenario;
    recipes_validate_against_inventory(&next.book, &next.inv);
    destroy(app);
    *app = next;
    size_t valid = 0;
    for (size_t r = 0; r < next.book.count; r++) {
        valid += next.book.recipes[r].is_valid;
    }
    printf("\n  SENARYO %d    %s    %s\n", scenario, scenario == 1 ? "Tek parti" : "Çoklu parti", stock);
    printf("  %lu malzeme    %lu parti    %lu/%lu tarif tek başına yapılabilir\n",
           (unsigned long)next.inv.ing_count, (unsigned long)next.inv.lot_count, (unsigned long)valid,
           (unsigned long)next.book.count);
    return true;
}
static bool save(App *app) {
#ifdef _WIN32
    _mkdir("kayitlar");
#else
    mkdir("kayitlar", 0755);
#endif
    const char *path = saves[app->scenario - 1];
    if (!inv_save_csv(&app->inv, path)) {
        puts("  Kayıt yazılamadı. Klasör izinlerini kontrol edin.");
        return false;
    }
    app->dirty = false;
    printf("  Kaydedildi    %s\n", path);
    return true;
}
static bool discard(App *app) {
    return !app->dirty || yes("  Kaydedilmemiş değişiklikler silinsin mi? [e/h] ");
}
static void table(const Inventory *inv) {
    int algo = number("  1 Merge Sort    2 Quick Sort    Seçim [1]  ", 1);
    int crit = number("  1 Kalan gün     2 Malzeme kodu  Seçim [1]  ", 1);
    if ((algo != 1 && algo != 2) || (crit != 1 && crit != 2)) {
        puts("  Seçim geçersiz.");
        return;
    }
    StockLot *a = malloc(inv->lot_count * sizeof(*a));
    if (!a) {
        puts("  Bellek yetersiz.");
        return;
    }
    memcpy(a, inv->lots, inv->lot_count * sizeof(*a));
    LotCompareFn cmp = crit == 2 ? lot_cmp_name : lot_cmp_expiry;
    SortMetrics m = {0};
    if (algo == 2) {
        quick_sort_lots(a, inv->lot_count, cmp, &m);
    } else if (!merge_sort_lots(a, inv->lot_count, cmp, &m)) {
        free(a);
        puts("  Bellek yetersiz.");
        return;
    }
    printf("\n  %s    %.4f ms    %llu karşılaştırma    %llu taşıma\n",
           algo == 2 ? "Quick Sort" : "Merge Sort", m.elapsed_ms, (unsigned long long)m.comparisons,
           (unsigned long long)m.moves);
    printf("  Ek dizi %lu B (çağrı yığını hariç)    Sıra kontrolü %s\n", (unsigned long)m.aux_bytes,
           lots_is_sorted(a, inv->lot_count, cmp) ? "OK" : "HATA");
    for (size_t j = 0; j < inv->lot_count; j++) {
        if (j && j % 12 == 0 && !yes("  Sonraki 12 kayıt gösterilsin mi? [e/h] ")) {
            break;
        }
        if (j % 12 == 0) {
            puts("\n  Parti    Malzeme kodu           Miktar     TL/kg-L    Gün   Durum");
        }
        StockLot *l = &a[j];
        const char *st = l->is_purged                              ? "İmha"
                         : !l->qty                                 ? "Tükendi"
                         : l->days_left <= PRIORITY_THRESHOLD_DAYS ? "Öncelikli"
                                                                   : "Normal";
        printf("  %-8.8s %-20.20s %7d %-2s  %8.2f %5d   %s\n", l->lot_id, l->code, l->qty, l->unit,
               l->price_tl_kg, l->days_left, st);
    }
    free(a);
}
static void search(Inventory *inv) {
    char code[MAX_CODE_LEN];
    if (!line("  Malzeme kodu [tereyagi]  ", code, sizeof(code))) {
        return;
    }
    if (!*code) {
        strcpy(code, "tereyagi");
    }
    SortMetrics prep = {0};
    if (!search_ensure_name_index(inv, &prep)) {
        puts("  İndeks kurulamadı.");
        return;
    }
    SearchMetrics m[] = {search_linear_ingredient(inv, code), search_binary_ingredient(inv, code),
                         search_hash_ingredient(inv, code)};
    const char *labels[] = {"Linear Search", "Binary Search", "FNV-1a Hash"};
    puts("\n  Yöntem            Sonuç          Adım      Süre (µs)");
    for (int i = 0; i < 3; i++) {
        printf("  %-16s  %-10s %8llu %14.3f\n", labels[i], m[i].found ? "Var" : "Yok",
               (unsigned long long)m[i].comparisons, m[i].elapsed_us);
    }
    printf("  İndeks hazırlığı %.4f ms    Hash doluluğu %%%.1f\n", prep.elapsed_ms,
           100 * ht_load_factor(&inv->hash_table));
    puts("  Adım, hash için yoklama, diğerleri için karşılaştırma sayısıdır.");
    if (m[2].found) {
        inv_print_ingredient_detail(inv, m[2].index);
    }
}
static void alerts(const App *app) {
    puts("\n  Kritik stoklar         Kalan         Eşik          Eksik");
    if (!inv_check_critical_thresholds(&app->inv, true)) {
        puts("  Kritik seviyede malzeme yok.");
    }
    printf("  Birikmiş fire  %.2f TL\n", app->inv.total_waste_tl);
    puts("\n  Hazırlanamayan tarifler");
    for (size_t i = 0; i < app->book.count; i++) {
        const Recipe *r = &app->book.recipes[i];
        if (!r->is_valid) {
            printf("  %-4s  %s\n        %s\n", r->id, r->name, r->invalid_reason);
        }
    }
}
static void add(App *app) {
    char code[MAX_CODE_LEN], name[MAX_NAME_LEN], unit[MAX_UNIT_LEN], buf[48], *end;
    if (!line("  Malzeme kodu (ör. tereyagi)  ", code, sizeof(code)) || !*code) {
        return;
    }
    if (strspn(code, "abcdefghijklmnopqrstuvwxyz0123456789_") != strlen(code)) {
        puts("  Küçük İngilizce harf, rakam ve alt çizgi kullanın.");
        return;
    }
    SearchMetrics m = search_hash_ingredient(&app->inv, code);
    int threshold;
    if (m.found) {
        IngredientEntry *e = &app->inv.ingredients[m.index];
        strcpy(name, e->display_name);
        strcpy(unit, e->unit);
        threshold = e->min_threshold;
        printf("  %s    Mevcut stok %d %s\n", name, e->total_usable_qty, unit);
    } else {
        if (!line("  Malzeme adı  ", name, sizeof(name)) ||
            !line("  Birim [g/ml]  ", unit, sizeof(unit))) {
            return;
        }
        if (!*unit) {
            strcpy(unit, "g");
        }
        threshold = number("  Kritik stok eşiği  ", 0);
    }
    int qty = number("  Eklenecek miktar (g veya ml)  ", 0);
    if (!line("  Alış fiyatı (TL/kg veya TL/L)  ", buf, sizeof(buf))) {
        return;
    }
    char *comma = strchr(buf, ',');
    if (comma) {
        *comma = '.';
    }
    double price = strtod(buf, &end);
    int days = number("  Kalan gün (bugün için 0)  ", INT_MIN);
    if (qty <= 0 || threshold < 0 || days < 0 || end == buf || *end || !isfinite(price) || price < 0 ||
        !inv_add_lot(&app->inv, NULL, code, name, qty, threshold, unit, price, days)) {
        puts("  Eklenemedi. Miktar, birim, fiyat ve gün bilgilerini kontrol edin.");
        return;
    }
    app->dirty = true;
    recipes_validate_against_inventory(&app->book, &app->inv);
    m = search_hash_ingredient(&app->inv, code);
    if (m.found) {
        inv_print_ingredient_detail(&app->inv, m.index);
    }
}
static bool compare(const App *app) {
    const Inventory *inv = &app->inv;
    const RecipeBook *b = &app->book;
    MenuResult g = optimize_menu_greedy(inv, b), t = optimize_menu_backtracking(inv, b),
               d = optimize_menu_branch_and_bound(inv, b);
    optimizer_print_comparison(b, &g, &t, &d);
    return t.found && d.found && t.soup_idx == d.soup_idx && t.main_idx == d.main_idx &&
           t.side_idx == d.side_idx && dabs(t.weighted_score - d.weighted_score) < 1e-6;
}
static void cook(App *app) {
    RecipeBook *b = &app->book;
    Inventory *inv = &app->inv;
    MenuResult r = optimize_menu_branch_and_bound(inv, b);
    if (!r.found) {
        puts("  Mevcut stokla tam menü hazırlanamadı.");
        return;
    }
    printf("\n  %s\n  %s\n  %s\n  %.2f puan    %.2f TL öncelikli stok\n", b->recipes[r.soup_idx].name,
           b->recipes[r.main_idx].name, b->recipes[r.side_idx].name, r.weighted_score,
           r.raw_priority_tl);
    if (!yes("  Menü pişirilsin ve stoktan düşülsün mü? [e/h] ")) {
        return;
    }
    if (!menu_commit_cook(inv, b, r.soup_idx, r.main_idx, r.side_idx, NULL, NULL)) {
        puts("  İşlem yapılamadı.");
        return;
    }
    recipes_validate_against_inventory(b, inv);
    app->dirty = true;
    puts("  Menü hazır. Önce tarihi en yakın partiler kullanıldı.");
    if (yes("  Güncel stok kaydedilsin mi? [e/h] ")) {
        save(app);
    }
}
static bool demo(int scenario) {
    App a = {0};
    if (!load(&a, scenario, true)) {
        return false;
    }
    bool ok = compare(&a);
    if (ok) {
        Inventory *inv = &a.inv;
        MenuResult r = optimize_menu_branch_and_bound(inv, &a.book);
        ok = menu_commit_cook(inv, &a.book, r.soup_idx, r.main_idx, r.side_idx, NULL, NULL);
        SearchMetrics m = search_hash_ingredient(inv, "tereyagi");
        if (ok && m.found) {
            IngredientEntry *e = &inv->ingredients[m.index];
            puts("\n  FEFO örneği    Tereyağı, pişirme sonrası");
            for (size_t i = 0; i < e->lot_count; i++) {
                StockLot *l = &inv->lots[e->lot_indices[i]];
                printf("  %s    %3d gün    %5d g kaldı\n", l->lot_id, l->days_left, l->qty);
            }
        }
        int purged;
        double cost = inv_advance_day(inv, false, &purged);
        printf("  Ertesi gün    %d partide %.2f TL yeni fire\n", purged, cost);
    }
    puts("  Sunum tamamlandı. Kayıtlar ve aktif stok değişmedi.");
    destroy(&a);
    return ok;
}
static void menu(const App *a) {
    printf("\n  LOKANTA   /   S%d    Gün %d    Fire %.2f TL    Kritik stok %d%s\n", a->scenario,
           a->inv.current_day, a->inv.total_waste_tl, inv_check_critical_thresholds(&a->inv, false),
           a->dirty ? "    [Kaydedilmedi]" : "");
    puts("  ----------------------------------------------------------------------\n"
         "   1  Stokları sırala              5  Menüleri karşılaştır\n"
         "   2  Malzeme ara                  6  Pişir ve stoktan düş\n"
         "   3  Uyarılar ve fire             7  Bir gün ilerlet\n"
         "   4  Stok ekle                    8  Testleri çalıştır\n"
         "   9  Performans deneyleri        10  Senaryo değiştir\n"
         "  12  Başlangıç verisini aç       13  Stoğu kaydet\n"
         "  14  Sunum (geçici)              11  Çıkış");
}
int main(int argc, char **argv) {
    setup();
    int scenario = 1;
    bool demo_mode = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--test")) {
            return run_all_tests() ? 0 : 1;
        }
        if (!strcmp(argv[i], "--benchmark")) {
            return run_full_benchmark_suite() ? 0 : 1;
        }
        if (!strcmp(argv[i], "--scenario2")) {
            scenario = 2;
        } else if (!strcmp(argv[i], "--demo")) {
            demo_mode = true;
        } else {
            puts("lokanta_app [--scenario2] [--demo] | --test | --benchmark");
            return strcmp(argv[i], "--help") && strcmp(argv[i], "-h") ? 1 : 0;
        }
    }
    if (demo_mode) {
        return demo(scenario) ? 0 : 1;
    }
    App app = {0};
    if (!load(&app, scenario, false)) {
        if (!exists(saves[scenario - 1]) || !load(&app, scenario, true)) {
            return 1;
        }
        puts("  Kayıt okunamadı. Başlangıç verisi açıldı.");
    }
    bool running = true, full = true;
    while (running && !feof(stdin)) {
        if (full) {
            menu(&app);
        } else {
            printf("\n  S%d  Gün %d  Kritik %d%s   [Enter] Tüm seçenekler    [11] Çıkış\n", app.scenario,
                   app.inv.current_day, inv_check_critical_thresholds(&app.inv, false),
                   app.dirty ? "  *Kaydedilmedi" : "");
        }
        int choice = number("  Seçiminiz  ", -1);
        full = false;
        if (feof(stdin) && choice == -1) {
            break;
        }
        switch (choice) {
        case -1:
            full = true;
            break;
        case 1:
            table(&app.inv);
            break;
        case 2:
            search(&app.inv);
            break;
        case 3:
            alerts(&app);
            break;
        case 4:
            add(&app);
            break;
        case 5:
            compare(&app);
            break;
        case 6:
            cook(&app);
            break;
        case 7: {
            int n;
            double waste = inv_advance_day(&app.inv, false, &n);
            app.dirty = true;
            recipes_validate_against_inventory(&app.book, &app.inv);
            printf("  Gün %d    %d parti imha edildi. Yeni fire %.2f TL\n", app.inv.current_day, n,
                   waste);
            break;
        }
        case 8:
            run_all_tests();
            break;
        case 9:
            if (!run_full_benchmark_suite()) {
                puts("  Deney tamamlanamadı.");
            }
            break;
        case 10:
            if (discard(&app)) {
                load(&app, 3 - app.scenario, false);
            }
            full = true;
            break;
        case 11:
        case 0:
            if (discard(&app)) {
                running = false;
            }
            break;
        case 12:
            if (discard(&app) && load(&app, app.scenario, true)) {
                puts("  Başlangıç verisi açıldı. Önceki kayıt 13 ile kaydedene kadar korunur.");
            }
            break;
        case 13:
            if (yes("  Güncel stok dosyasına yazılsın mı? [e/h] ")) {
                save(&app);
            }
            break;
        case 14:
            demo(app.scenario);
            break;
        default:
            puts("  1 ile 14 arasında bir seçim yapın.");
            break;
        }
    }
    destroy(&app);
    return 0;
}
