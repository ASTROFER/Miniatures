#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <ctime>
#include <deque>
#include <map>
#include <mutex>
#include <regex>
#include <sstream>
#include <string>

#include "httplib.h"
#include "json.hpp"

using namespace std;
using json = nlohmann::json;
namespace fs = std::filesystem;

#ifdef _WIN32
const string NULL_DEVICE = "NUL";
#else
const string NULL_DEVICE = "/dev/null";
#endif

string extractVideoId(const string& url) {
    static const regex re(R"((?:v=|shorts/|embed/|youtu\.be/)([a-zA-Z0-9_-]{11}))");
    smatch m;
    return regex_search(url, m, re) ? m[1].str() : "";
}

bool isYouTubeVideoAvailable(const string& cleanUrl) {
    string cmd = "curl -s -o " + NULL_DEVICE + " -w \"%{http_code}\" "
                 "\"https://www.youtube.com/oembed?url=" + cleanUrl + "&format=json\" > status.txt";
    system(cmd.c_str());

    ifstream in("status.txt");
    string code;
    in >> code;
    in.close();
    remove("status.txt");

    return code == "200";
}

bool cleanVttToFile(const string& vttPath, const string& outFile) {
    ifstream in(vttPath);
    if (!in.is_open()) return false;

    ofstream out(outFile);
    if (!out.is_open()) return false;

    regex tagRegex("<[^>]*>");
    string line, prev;

    while (getline(in, line)) {
        if (line.empty() || line.find("-->") != string::npos ||
            line.rfind("WEBVTT", 0) == 0 || line.rfind("Kind:", 0) == 0 ||
            line.rfind("Language:", 0) == 0) {
            continue;
        }

        line = regex_replace(line, tagRegex, "");
        if (!line.empty() && line != prev) {
            out << line << '\n';
            prev = line;
        }
    }
    return true;
}

string findVttFile() {
    for (const auto& entry : fs::directory_iterator(".")) {
        string name = entry.path().filename().string();
        if (name.rfind("sub_temp", 0) == 0 && entry.path().extension() == ".vtt") {
            return name;
        }
    }
    return "";
}

void removeOldVttFiles() {
    string name;
    while (!(name = findVttFile()).empty()) remove(name.c_str());
}

bool transcribeVideo(const string& videoUrl, const string& outputPath = "transcript.txt") {
    removeOldVttFiles();

    string cmd = "yt-dlp --quiet --skip-download --write-subs --write-auto-subs "
                 "--sub-langs \"en.*,hi\" -o \"sub_temp.%(ext)s\" \"" + videoUrl + "\"";

    if (system(cmd.c_str()) != 0) {
        cerr << "yt-dlp failed. Is it installed and on your PATH?\n";
        return false;
    }

    string vttFile = findVttFile();
    if (vttFile.empty()) return false;

    bool ok = cleanVttToFile(vttFile, outputPath);
    removeOldVttFiles();
    return ok;
}

size_t countWords(const string& text) {
    istringstream iss(text);
    string w;
    size_t n = 0;
    while (iss >> w) n++;
    return n;
}

string buildPrompt(const string& style) {
    if (style == "short")
        return "Summarize this YouTube transcript in 3-4 sentences:\n\n";
    if (style == "bullets")
        return "Summarize this YouTube transcript as a bulleted list of the key points:\n\n";
    return "Provide a clear, structured summary with key takeaways of this YouTube transcript:\n\n";
}

string summarizeTranscript(const string& transcriptPath, const string& apiKey,
                           const string& style = "detailed", bool* ok = nullptr) {
    if (ok) *ok = false;
    ifstream in(transcriptPath);
    if (!in.is_open()) return "Failed to open transcript file.";

    stringstream buf;
    buf << in.rdbuf();
    string transcript = buf.str();
    if (transcript.empty()) return "Transcript is empty.";

    size_t words = countWords(transcript);
    if (words > 150000) {
        cerr << "Warning: transcript is very long (" << words << " words). This may fail.\n";
    }

    string prompt = buildPrompt(style) + transcript;

    json payload = {
        {"contents", {{ {"parts", {{ {"text", prompt} }}} }}}
    };

    ofstream reqFile("payload.json");
    reqFile << payload.dump(-1, ' ', false, json::error_handler_t::replace);
    reqFile.close();

    string cmd = "curl -s -X POST "
                 "\"https://generativelanguage.googleapis.com/v1beta/models/gemini-2.5-flash:generateContent\" "
                 "-H \"Content-Type: application/json\" "
                 "-H \"x-goog-api-key: " + apiKey + "\" "
                 "-d @payload.json > response.json";
    int rc = system(cmd.c_str());

    ifstream resFile("response.json");
    stringstream resBuf;
    resBuf << resFile.rdbuf();
    string response = resBuf.str();
    resFile.close();

    remove("payload.json");
    remove("response.json");

    if (rc != 0) return "Network request failed (curl error). Check your internet connection.";

    try {
        json j = json::parse(response);
        if (j.contains("error")) {
            return "API error: " + j["error"].value("message", "unknown error");
        }
        string text = j["candidates"][0]["content"]["parts"][0]["text"].get<string>();
        if (ok) *ok = true;
        return text;
    } catch (const exception& e) {
        return string("Could not read the response: ") + e.what() + "\n" + response;
    }
}

bool allowRequest(const string& ip) {
    static mutex m;
    static map<string, deque<time_t>> hits;
    const size_t limit = 10;
    const time_t window = 3600;
    time_t now = time(nullptr);

    lock_guard<mutex> lock(m);
    if (hits.size() > 10000) hits.clear();
    deque<time_t>& q = hits[ip];
    while (!q.empty() && now - q.front() > window) q.pop_front();
    if (q.size() >= limit) return false;
    q.push_back(now);
    return true;
}

string clientIp(const httplib::Request& req, bool trustProxy) {
    if (trustProxy) {
        string fwd = req.get_header_value("X-Forwarded-For");
        if (!fwd.empty()) return fwd.substr(0, fwd.find(','));
    }
    return req.remote_addr;
}

int runServer(const string& apiKey) {
    const char* portEnv = getenv("PORT");
    const int port = portEnv ? atoi(portEnv) : 8080;
    const bool hosted = portEnv != nullptr;
    const string host = hosted ? "0.0.0.0" : "127.0.0.1";

    httplib::Server svr;
    mutex workMutex;

    svr.set_payload_max_length(4096);
    if (!svr.set_mount_point("/", "./public")) {
        cerr << "Folder ./public not found. Run the program from the project folder.\n";
        return 1;
    }

    svr.Post("/api/summarize", [&](const httplib::Request& req, httplib::Response& res) {
        auto fail = [&](int status, const string& msg) {
            res.status = status;
            res.set_content(json{{"error", msg}}.dump(), "application/json");
        };

        json body = json::parse(req.body, nullptr, false);
        if (body.is_discarded() || !body.is_object() ||
            !body.contains("url") || !body["url"].is_string()) {
            fail(400, "Send a JSON body with a url field.");
            return;
        }

        string id = extractVideoId(body["url"].get<string>());
        if (id.empty()) {
            fail(400, "That does not look like a valid YouTube URL.");
            return;
        }

        string style = "detailed";
        if (body.contains("style") && body["style"].is_string()) {
            style = body["style"].get<string>();
        }

        if (!allowRequest(clientIp(req, hosted))) {
            fail(429, "Too many requests. Please try again later.");
            return;
        }

        lock_guard<mutex> lock(workMutex);

        const string cleanUrl = "https://www.youtube.com/watch?v=" + id;
        if (!isYouTubeVideoAvailable(cleanUrl)) {
            fail(404, "Video is unavailable or private.");
            return;
        }
        if (!transcribeVideo(cleanUrl, "transcript.txt")) {
            fail(422, "No subtitles are available for this video.");
            return;
        }

        bool ok = false;
        string summary = summarizeTranscript("transcript.txt", apiKey, style, &ok);
        if (!ok) {
            cerr << "Summarize failed: " << summary << '\n';
            fail(502, "The summarizer failed. Please try again later.");
            return;
        }

        res.set_content(
            json{{"summary", summary}}.dump(-1, ' ', false, json::error_handler_t::replace),
            "application/json");
    });

    cout << "Server running. Open http://localhost:" << port << " in your browser." << endl;
    if (!svr.listen(host, port)) {
        cerr << "Could not start the server on port " << port << ". Is it already in use?\n";
        return 1;
    }
    return 0;
}

int main(int argc, char* argv[]) {
    const char* key = getenv("GEMINI_API_KEY");
    if (!key) {
        cerr << "Set the GEMINI_API_KEY environment variable first.\n";
        return 1;
    }
    const string apiKey = key;

    if (argc >= 2 && string(argv[1]) == "--serve") {
        return runServer(apiKey);
    }

    string url;
    if (argc >= 2) {
        url = argv[1];
    } else {
        cout << "Enter YouTube URL: ";
        cin >> url;
    }
    string style = (argc >= 3) ? argv[2] : "detailed";

    string id = extractVideoId(url);
    if (id.empty()) {
        cerr << "That does not look like a valid YouTube URL.\n";
        return 1;
    }
    const string cleanUrl = "https://www.youtube.com/watch?v=" + id;

    if (!isYouTubeVideoAvailable(cleanUrl)) {
        cerr << "Video is unavailable or private.\n";
        return 1;
    }

    if (!transcribeVideo(cleanUrl, "transcript.txt")) {
        cerr << "Failed to transcribe video (no subtitles available).\n";
        return 1;
    }

    cout << "Transcript saved to transcript.txt\nSummarizing...\n\n";
    string summary = summarizeTranscript("transcript.txt", apiKey, style);
    cout << summary << '\n';

    ofstream out("summary.txt");
    out << summary << '\n';
    out.close();
    cout << "\nSaved to summary.txt\n";

    return 0;
}