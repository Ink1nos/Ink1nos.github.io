// Pakkanen v2 — pakastimien NFC-inventaarion backend
// Tägi = pakastin. Pakastimen sisällä tuotteita, määrä kasvaa automaattisesti
// kun samaa tuotetta (nimi+yksikkö) lisätään uudelleen samaan pakastimeen.
//
// C++ REST API + SQLite. Käyttää cpp-httplib + nlohmann/json (header-only).

#include "include/httplib.h"
#include "include/json.hpp"
#include <sqlite3.h>
#include <iostream>
#include <mutex>
#include <string>
#include <algorithm>
#include <cctype>

using json = nlohmann::json;

static sqlite3* db = nullptr;
static std::mutex db_mutex;
static std::string API_KEY;              // tyhjä = auth pois päältä
static std::string ALLOWED_ORIGIN = "*";

// ---------- Apufunktiot ----------
std::string normalize(const std::string& s) {
    std::string out = s;
    // trim
    size_t start = out.find_first_not_of(" \t\n\r");
    size_t end = out.find_last_not_of(" \t\n\r");
    out = (start == std::string::npos) ? "" : out.substr(start, end - start + 1);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c){ return std::tolower(c); });
    return out;
}

std::string getCol(sqlite3_stmt* stmt, int idx) {
    const unsigned char* text = sqlite3_column_text(stmt, idx);
    return text ? reinterpret_cast<const char*>(text) : "";
}

void setCors(httplib::Response& res) {
    res.set_header("Access-Control-Allow-Origin", ALLOWED_ORIGIN);
    res.set_header("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
    res.set_header("Access-Control-Allow-Headers", "Content-Type, X-Api-Key");
}

// Palauttaa true jos pyyntö sai jatkaa, false jos torjuttiin (401 asetettu res:iin)
bool checkAuth(const httplib::Request& req, httplib::Response& res) {
    if (API_KEY.empty()) return true; // auth ei käytössä
    auto key = req.get_header_value("X-Api-Key");
    if (key != API_KEY) {
        setCors(res);
        res.status = 401;
        res.set_content(json{{"error", "Virheellinen tai puuttuva API-avain"}}.dump(), "application/json");
        return false;
    }
    return true;
}

// ---------- Tietokannan alustus ----------
bool initDb(const std::string& path) {
    if (sqlite3_open(path.c_str(), &db) != SQLITE_OK) {
        std::cerr << "Tietokannan avaus epaonnistui: " << sqlite3_errmsg(db) << std::endl;
        return false;
    }
    const char* sql =
        "CREATE TABLE IF NOT EXISTS freezers ("
        "  tag_id TEXT PRIMARY KEY,"
        "  name TEXT NOT NULL,"
        "  created_at TEXT DEFAULT CURRENT_TIMESTAMP"
        ");"
        "CREATE TABLE IF NOT EXISTS items ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  freezer_id TEXT NOT NULL,"
        "  name TEXT NOT NULL,"
        "  name_norm TEXT NOT NULL,"
        "  category TEXT,"
        "  subcategory TEXT DEFAULT '',"
        "  subcategory_norm TEXT DEFAULT '',"
        "  amount REAL NOT NULL DEFAULT 0,"
        "  unit TEXT,"
        "  frozen TEXT,"
        "  expiry TEXT,"
        "  note TEXT,"
        "  updated_at TEXT DEFAULT CURRENT_TIMESTAMP,"
        "  FOREIGN KEY(freezer_id) REFERENCES freezers(tag_id)"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_items_freezer ON items(freezer_id);";
    char* errMsg = nullptr;
    if (sqlite3_exec(db, sql, nullptr, nullptr, &errMsg) != SQLITE_OK) {
        std::cerr << "Taulun luonti epaonnistui: " << errMsg << std::endl;
        sqlite3_free(errMsg);
        return false;
    }
    // Migraatio vanhoille tietokannoille (virhe ohitetaan jos sarake on jo olemassa)
    sqlite3_exec(db, "ALTER TABLE items ADD COLUMN subcategory TEXT DEFAULT '';", nullptr, nullptr, nullptr);
    sqlite3_exec(db, "ALTER TABLE items ADD COLUMN subcategory_norm TEXT DEFAULT '';", nullptr, nullptr, nullptr);
    return true;
}

json freezerRowToJson(sqlite3_stmt* stmt) {
    return json{{"tagId", getCol(stmt, 0)}, {"name", getCol(stmt, 1)}};
}

json itemRowToJson(sqlite3_stmt* stmt) {
    // id, freezer_id, name, category, amount, unit, frozen, expiry, note
    return json{
        {"id",       sqlite3_column_int(stmt, 0)},
        {"freezerId", getCol(stmt, 1)},
        {"name",     getCol(stmt, 2)},
        {"category", getCol(stmt, 3)},
        {"subcategory", getCol(stmt, 4)},
        {"amount",   sqlite3_column_double(stmt, 5)},
        {"unit",     getCol(stmt, 6)},
        {"frozen",   getCol(stmt, 7)},
        {"expiry",   getCol(stmt, 8)},
        {"note",     getCol(stmt, 9)}
    };
}

int main(int argc, char** argv) {
    std::string dbPath = "pakkanen.db";
    int port = 8080;
    if (argc > 1) dbPath = argv[1];
    if (argc > 2) port = std::stoi(argv[2]);
    if (argc > 3) API_KEY = argv[3];
    if (argc > 4) ALLOWED_ORIGIN = argv[4];

    if (!initDb(dbPath)) return 1;

    httplib::Server svr;

    svr.Options(R"(.*)", [](const httplib::Request&, httplib::Response& res) {
        setCors(res);
        res.status = 204;
    });

    svr.Get("/api/health", [](const httplib::Request&, httplib::Response& res) {
        setCors(res);
        res.set_content(json{{"status", "ok"}, {"service", "pakkanen-backend"}, {"auth", !API_KEY.empty()}}.dump(), "application/json");
    });

    // ---------- Pakastimet ----------

    // GET /api/freezers -> kaikki rekisteröidyt pakastimet + tuotemäärä
    svr.Get("/api/freezers", [](const httplib::Request& req, httplib::Response& res) {
        if (!checkAuth(req, res)) return;
        std::lock_guard<std::mutex> lock(db_mutex);
        setCors(res);
        json result = json::array();
        const char* sql =
            "SELECT f.tag_id, f.name, COUNT(i.id) as cnt "
            "FROM freezers f LEFT JOIN items i ON i.freezer_id = f.tag_id "
            "GROUP BY f.tag_id ORDER BY f.created_at ASC;";
        sqlite3_stmt* stmt;
        if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                result.push_back(json{
                    {"tagId", getCol(stmt, 0)},
                    {"name", getCol(stmt, 1)},
                    {"itemCount", sqlite3_column_int(stmt, 2)}
                });
            }
        }
        sqlite3_finalize(stmt);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/freezers -> rekisteröi uusi pakastin tai nimeä uudelleen { tagId, name }
    svr.Post("/api/freezers", [](const httplib::Request& req, httplib::Response& res) {
        if (!checkAuth(req, res)) return;
        std::lock_guard<std::mutex> lock(db_mutex);
        setCors(res);
        try {
            json body = json::parse(req.body);
            std::string tagId = body.value("tagId", "");
            std::string name  = body.value("name", "");
            if (tagId.empty() || name.empty()) {
                res.status = 400;
                res.set_content(json{{"error", "tagId ja name ovat pakollisia"}}.dump(), "application/json");
                return;
            }
            const char* sql =
                "INSERT INTO freezers (tag_id, name) VALUES (?, ?) "
                "ON CONFLICT(tag_id) DO UPDATE SET name=excluded.name;";
            sqlite3_stmt* stmt;
            sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr);
            sqlite3_bind_text(stmt, 1, tagId.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 2, name.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_step(stmt);
            sqlite3_finalize(stmt);
            res.set_content(json{{"ok", true}, {"tagId", tagId}, {"name", name}}.dump(), "application/json");
        } catch (const std::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Virheellinen pyynto: ") + e.what()}}.dump(), "application/json");
        }
    });

    // DELETE /api/freezers/:tagId -> poistaa pakastimen ja sen tuotteet
    svr.Delete(R"(/api/freezers/([^/]+))", [](const httplib::Request& req, httplib::Response& res) {
        if (!checkAuth(req, res)) return;
        std::lock_guard<std::mutex> lock(db_mutex);
        setCors(res);
        std::string tagId = req.matches[1];
        sqlite3_stmt* stmt;
        sqlite3_prepare_v2(db, "DELETE FROM items WHERE freezer_id = ?;", -1, &stmt, nullptr);
        sqlite3_bind_text(stmt, 1, tagId.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(stmt); sqlite3_finalize(stmt);
        sqlite3_prepare_v2(db, "DELETE FROM freezers WHERE tag_id = ?;", -1, &stmt, nullptr);
        sqlite3_bind_text(stmt, 1, tagId.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(stmt); sqlite3_finalize(stmt);
        res.set_content(json{{"ok", true}}.dump(), "application/json");
    });

    // ---------- Tuotteet ----------

    // GET /api/freezers/:tagId/items -> pakastimen tuotteet
    svr.Get(R"(/api/freezers/([^/]+)/items)", [](const httplib::Request& req, httplib::Response& res) {
        if (!checkAuth(req, res)) return;
        std::lock_guard<std::mutex> lock(db_mutex);
        setCors(res);
        std::string tagId = req.matches[1];
        json result = json::array();
        const char* sql =
            "SELECT id, freezer_id, name, category, subcategory, amount, unit, frozen, expiry, note "
            "FROM items WHERE freezer_id = ? ORDER BY expiry ASC, name ASC;";
        sqlite3_stmt* stmt;
        sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr);
        sqlite3_bind_text(stmt, 1, tagId.c_str(), -1, SQLITE_TRANSIENT);
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            result.push_back(itemRowToJson(stmt));
        }
        sqlite3_finalize(stmt);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/freezers/:tagId/items -> lisää tuote; kasvattaa määrää jos sama nimi+yksikkö löytyy jo
    svr.Post(R"(/api/freezers/([^/]+)/items)", [](const httplib::Request& req, httplib::Response& res) {
        if (!checkAuth(req, res)) return;
        std::lock_guard<std::mutex> lock(db_mutex);
        setCors(res);
        std::string tagId = req.matches[1];
        try {
            json body = json::parse(req.body);
            std::string name     = body.value("name", "");
            std::string category = body.value("category", "");
            std::string subcategory = body.value("subcategory", "");
            std::string subNorm = normalize(subcategory);
            double amount        = body.value("amount", 0.0);
            std::string unit     = body.value("unit", "");
            std::string frozen   = body.value("frozen", "");
            std::string expiry   = body.value("expiry", "");
            std::string note     = body.value("note", "");

            if (name.empty()) {
                res.status = 400;
                res.set_content(json{{"error", "name on pakollinen"}}.dump(), "application/json");
                return;
            }

            // Varmista että pakastin on olemassa
            sqlite3_stmt* checkStmt;
            sqlite3_prepare_v2(db, "SELECT 1 FROM freezers WHERE tag_id = ?;", -1, &checkStmt, nullptr);
            sqlite3_bind_text(checkStmt, 1, tagId.c_str(), -1, SQLITE_TRANSIENT);
            bool exists = sqlite3_step(checkStmt) == SQLITE_ROW;
            sqlite3_finalize(checkStmt);
            if (!exists) {
                res.status = 404;
                res.set_content(json{{"error", "Pakastinta ei ole rekisteroity. Nimea tagi ensin."}}.dump(), "application/json");
                return;
            }

            std::string nameNorm = normalize(name);

            // Etsi olemassa oleva rivi jolla sama normalisoitu nimi + yksikko tässä pakastimessa
            sqlite3_stmt* findStmt;
            const char* findSql =
                "SELECT id, amount FROM items WHERE freezer_id = ? AND name_norm = ? AND unit = ? AND subcategory_norm = ? LIMIT 1;";
            sqlite3_prepare_v2(db, findSql, -1, &findStmt, nullptr);
            sqlite3_bind_text(findStmt, 1, tagId.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(findStmt, 2, nameNorm.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(findStmt, 3, unit.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(findStmt, 4, subNorm.c_str(), -1, SQLITE_TRANSIENT);

            bool merged = false;
            int existingId = -1;
            double existingAmount = 0;
            if (sqlite3_step(findStmt) == SQLITE_ROW) {
                merged = true;
                existingId = sqlite3_column_int(findStmt, 0);
                existingAmount = sqlite3_column_double(findStmt, 1);
            }
            sqlite3_finalize(findStmt);

            int resultId;
            if (merged) {
                double newAmount = existingAmount + amount;
                sqlite3_stmt* updStmt;
                const char* updSql =
                    "UPDATE items SET amount = ?, category = ?, frozen = ?, expiry = ?, note = ?, updated_at = CURRENT_TIMESTAMP "
                    "WHERE id = ?;";
                sqlite3_prepare_v2(db, updSql, -1, &updStmt, nullptr);
                sqlite3_bind_double(updStmt, 1, newAmount);
                sqlite3_bind_text(updStmt, 2, category.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(updStmt, 3, frozen.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(updStmt, 4, expiry.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(updStmt, 5, note.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(updStmt, 6, existingId);
                sqlite3_step(updStmt);
                sqlite3_finalize(updStmt);
                resultId = existingId;
            } else {
                sqlite3_stmt* insStmt;
                const char* insSql =
                    "INSERT INTO items (freezer_id, name, name_norm, category, subcategory, subcategory_norm, amount, unit, frozen, expiry, note) "
                    "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
                sqlite3_prepare_v2(db, insSql, -1, &insStmt, nullptr);
                sqlite3_bind_text(insStmt, 1, tagId.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(insStmt, 2, name.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(insStmt, 3, nameNorm.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(insStmt, 4, category.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(insStmt, 5, subcategory.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(insStmt, 6, subNorm.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_double(insStmt, 7, amount);
                sqlite3_bind_text(insStmt, 8, unit.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(insStmt, 9, frozen.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(insStmt, 10, expiry.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(insStmt, 11, note.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_step(insStmt);
                resultId = (int)sqlite3_last_insert_rowid(db);
                sqlite3_finalize(insStmt);
            }

            // Hae lopullinen rivi vastausta varten
            sqlite3_stmt* outStmt;
            sqlite3_prepare_v2(db,
                "SELECT id, freezer_id, name, category, subcategory, amount, unit, frozen, expiry, note FROM items WHERE id = ?;",
                -1, &outStmt, nullptr);
            sqlite3_bind_int(outStmt, 1, resultId);
            json itemJson;
            if (sqlite3_step(outStmt) == SQLITE_ROW) itemJson = itemRowToJson(outStmt);
            sqlite3_finalize(outStmt);

            res.set_content(json{{"ok", true}, {"merged", merged}, {"item", itemJson}}.dump(), "application/json");
        } catch (const std::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Virheellinen pyynto: ") + e.what()}}.dump(), "application/json");
        }
    });

    // PUT /api/items/:id -> päivitä tuote suoraan (esim. määrän korjaus käsin)
    svr.Put(R"(/api/items/(\d+))", [](const httplib::Request& req, httplib::Response& res) {
        if (!checkAuth(req, res)) return;
        std::lock_guard<std::mutex> lock(db_mutex);
        setCors(res);
        int id = std::stoi(req.matches[1]);
        try {
            json body = json::parse(req.body);
            std::string name     = body.value("name", "");
            std::string category = body.value("category", "");
            std::string subcategory = body.value("subcategory", "");
            std::string subNorm = normalize(subcategory);
            double amount        = body.value("amount", 0.0);
            std::string unit     = body.value("unit", "");
            std::string frozen   = body.value("frozen", "");
            std::string expiry   = body.value("expiry", "");
            std::string note     = body.value("note", "");
            std::string nameNorm = normalize(name);

            sqlite3_stmt* stmt;
            const char* sql =
                "UPDATE items SET name=?, name_norm=?, category=?, subcategory=?, subcategory_norm=?, amount=?, unit=?, frozen=?, expiry=?, note=?, "
                "updated_at=CURRENT_TIMESTAMP WHERE id=?;";
            sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr);
            sqlite3_bind_text(stmt, 1, name.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 2, nameNorm.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 3, category.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 4, subcategory.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 5, subNorm.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_double(stmt, 6, amount);
            sqlite3_bind_text(stmt, 7, unit.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 8, frozen.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 9, expiry.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 10, note.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(stmt, 11, id);
            sqlite3_step(stmt);
            sqlite3_finalize(stmt);
            res.set_content(json{{"ok", true}}.dump(), "application/json");
        } catch (const std::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Virheellinen pyynto: ") + e.what()}}.dump(), "application/json");
        }
    });

    // DELETE /api/items/:id
    svr.Delete(R"(/api/items/(\d+))", [](const httplib::Request& req, httplib::Response& res) {
        if (!checkAuth(req, res)) return;
        std::lock_guard<std::mutex> lock(db_mutex);
        setCors(res);
        int id = std::stoi(req.matches[1]);
        sqlite3_stmt* stmt;
        sqlite3_prepare_v2(db, "DELETE FROM items WHERE id = ?;", -1, &stmt, nullptr);
        sqlite3_bind_int(stmt, 1, id);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        res.set_content(json{{"ok", true}}.dump(), "application/json");
    });

    std::cout << "Pakkanen-backend v2 kaynnissa portissa " << port << " (tietokanta: " << dbPath << ")" << std::endl;
    std::cout << "API-avain: " << (API_KEY.empty() ? "EI KAYTOSSA (suosittelen asettamaan)" : "kaytossa") << std::endl;
    std::cout << "Sallittu origin: " << ALLOWED_ORIGIN << std::endl;
    svr.listen("0.0.0.0", port);

    sqlite3_close(db);
    return 0;
}
