#include <iostream>
#include <string>
#include <vector>
#include <map>
#include <numeric>
#include <fstream>
#include <sstream>
#include <windows.h>
#include "sqlite3.h"
#include <thread>
#include <mutex>
#include <chrono>
#include <shellapi.h>
#include <filesystem>
#include <stdexcept>
#include <algorithm>
#include <cmath>
#include <regex>

#include "ort_genai.h"
OgaGenerator* g_generator = nullptr; 
namespace fs = std::filesystem;
using namespace std::chrono_literals;
#pragma comment(lib, "shell32.lib")
std::unique_ptr<OgaTokenizer> g_tokenizer;
std::unique_ptr<OgaTokenizerStream> g_tokenizer_stream;
std::unique_ptr<OgaGeneratorParams> g_params;

const std::string MODEL_DIR_PATH = "model_assets";
std::string conversation_context = "Hello, this is your AI assistant.\n";
std::mutex context_mutex;


std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return std::wstring();
    int size_needed = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (size_needed == 0) { throw std::runtime_error("Failed to convert UTF-8 string to wide char."); }
    std::wstring wide(size_needed, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, wide.data(), size_needed);
    if (!wide.empty() && wide.back() == L'\0') { wide.pop_back(); }
    return wide;
}
void send_notification(const std::string& message) {
    const wchar_t* titleW = L"Напоминание";
    std::wstring messageW = Utf8ToWide(message);
    NOTIFYICONDATA nid = { 0 };
    nid.cbSize = sizeof(NOTIFYICONDATA);
    nid.hWnd = GetConsoleWindow(); nid.uID = 1; nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_USER | NIIF_NOSOUND | NIIF_RESPECT_QUIET_TIME;
    wcsncpy_s(reinterpret_cast<wchar_t*>(nid.szInfoTitle), _countof(nid.szInfoTitle), titleW, _TRUNCATE);
    if (messageW.length() < _countof(nid.szInfo)) {
        wcsncpy_s(reinterpret_cast<wchar_t*>(nid.szInfo), _countof(nid.szInfo), messageW.c_str(), _TRUNCATE);
    }
    else {
        wcsncpy_s(reinterpret_cast<wchar_t*>(nid.szInfo), _countof(nid.szInfo), L"Сообщение слишком длинное.", _TRUNCATE);
    }
    Shell_NotifyIcon(NIM_ADD, &nid);
    Shell_NotifyIcon(NIM_MODIFY, &nid);
    Shell_NotifyIcon(NIM_DELETE, &nid);
}
std::string load_conversation_context(sqlite3* db) {
    std::string context; sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(db, "SELECT context FROM conversation WHERE id=1;", -1, &stmt, 0) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) { context = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0)); }
    } sqlite3_finalize(stmt); return context;
}
void save_conversation_context(sqlite3* db, const std::string& context) {
    const char* sql = "REPLACE INTO conversation(id, context) VALUES(1, ?);"; sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, 0)) { sqlite3_bind_text(stmt, 1, context.c_str(), context.size(), SQLITE_STATIC); sqlite3_step(stmt); } sqlite3_finalize(stmt);
}
void init_database(sqlite3*& db) { sqlite3_open("conversation.db", &db); const char* sql = "CREATE TABLE IF NOT EXISTS conversation (id INTEGER PRIMARY KEY, context TEXT);"; sqlite3_exec(db, sql, nullptr, 0, nullptr); }

void reminder_thread(sqlite3* db, OgaModel* model) {
    while (true) {
        std::this_thread::sleep_for(5min);
    }
}

void user_input_thread(sqlite3* db, OgaModel* model) {
    std::ios_base::sync_with_stdio(false); std::cin.tie(NULL);
    std::cerr << "[USER_INPUT_THREAD DEBUG] Поток запущен." << std::endl;
    extern std::unique_ptr<OgaTokenizer> g_tokenizer;
    extern std::unique_ptr<OgaTokenizerStream> g_tokenizer_stream;
    extern std::unique_ptr<OgaGeneratorParams> g_params;
    OgaTokenizer* tokenizer_ptr = g_tokenizer.get();
    OgaTokenizerStream* stream_ptr = g_tokenizer_stream.get();
    OgaGeneratorParams* params_ptr = g_params.get();

    while (true) {
        std::string user_input;
        std::cout << "Вы: "; std::cout.flush();

        if (std::getline(std::cin, user_input)) {
            if (!user_input.empty()) {
                {
                    std::lock_guard<std::mutex> lock(context_mutex);
                    conversation_context += "Вы: " + user_input + "\nAssistant: ";
                    save_conversation_context(db, conversation_context);
                }

                std::cout << "Assistant: "; std::cout.flush();

                auto generator = OgaGenerator::Create(*model, *g_params);

                std::string prompt_for_encoding;
                {
                    std::lock_guard<std::mutex> lock(context_mutex);
                    auto pos = conversation_context.rfind("Вы: ");
                    if (pos != std::string::npos)
                        prompt_for_encoding = conversation_context.substr(pos);
                    else
                        prompt_for_encoding = conversation_context;
                }

                auto sequences = OgaSequences::Create();
                g_tokenizer->Encode(prompt_for_encoding.c_str(), *sequences);
                generator->AppendTokenSequences(*sequences);

                std::string full_response_text;
                while (!generator->IsDone()) {
                    generator->GenerateNextToken();
                    const auto num_tokens = generator->GetSequenceCount(0);
                    const auto new_token_id = generator->GetSequenceData(0)[num_tokens - 1];
                    std::string next_token_str = g_tokenizer_stream->Decode(new_token_id);
                    full_response_text += next_token_str;
                    std::cout << next_token_str << std::flush;
                }
                std::cout << std::endl;
                {
                    std::lock_guard<std::mutex> lock(context_mutex);    conversation_context += full_response_text + "\n";
                    save_conversation_context(db, conversation_context);
                }
            }
        }
        else { break; }
    }
}



int main() {
    SetConsoleOutputCP(CP_UTF8);
    sqlite3* db = nullptr;
    try {
        init_database(db);
        {
            std::lock_guard<std::mutex> lock(context_mutex);
            conversation_context = "Hello, this is your AI assistant.\n";
            save_conversation_context(db, conversation_context);
        }

        auto config = OgaConfig::Create(MODEL_DIR_PATH.c_str());
        auto model = OgaModel::Create(*config);

        std::cout << "Модель успешно загружена!" << std::endl;

        g_tokenizer = OgaTokenizer::Create(*model);       
        g_tokenizer_stream = OgaTokenizerStream::Create(*g_tokenizer);
        g_params = OgaGeneratorParams::Create(*model);

        g_params->SetSearchOption("max_length", 50);

        std::cout << "Приложение запущено. Ожидание ввода пользователя." << std::endl;

        std::thread rem_thread(reminder_thread, db, model.get());
        std::thread user_thread(user_input_thread, db, model.get());

        rem_thread.join();
        user_thread.join();
    }
    catch (const std::exception& e) {
        std::cerr << "Ошибка: " << e.what() << std::endl;
        if (db != nullptr) sqlite3_close(db);
        Sleep(10000);
        return -1;
    }
    if (db != nullptr) sqlite3_close(db);
    return 0;
}