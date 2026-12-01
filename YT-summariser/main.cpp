#include <cstdlib>
#include <curl/curl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <string>
#include <unordered_set>

using namespace std;
namespace fs = filesystem;

// Returns whether given link is actually a youtube link.
bool isValidYouTubeFormat(const string& url) {
    const regex ytRegex(
        R"(^(https?:\/\/)?(www\.|m\.)?(youtube\.com\/(watch\?v=|shorts\/|embed\/)|youtu\.be\/)[a-zA-Z0-9_-]{11}(&.*|\?.*)?$)"
    );
    return regex_match(url, ytRegex);
}

// Checks for link validity
bool isYouTubeVideoAvailable(const string& videoUrl) {
    if (!isValidYouTubeFormat(videoUrl)) {
        return false;
    }

    CURL* curl = curl_easy_init();
    if (!curl) return false;

    char* encodedUrl = curl_easy_escape(curl, videoUrl.c_str(), static_cast<int>(videoUrl.length()));
    if (!encodedUrl) {
        curl_easy_cleanup(curl);
        return false;
    }

    string oembedUrl = "https://www.youtube.com/oembed?url=" + string(encodedUrl) + "&format=json";
    curl_free(encodedUrl);

    curl_easy_setopt(curl, CURLOPT_URL, oembedUrl.c_str());
    curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);

    CURLcode res = curl_easy_perform(curl);
    long responseCode = 0;

    if (res == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &responseCode);
    }

    curl_easy_cleanup(curl);

    return (res == CURLE_OK) && (responseCode == 200);
}

// Strips VTT timestamps/tags/duplicates and writes clean text to outFile
bool cleanVttToFile(const string& vttPath, const string& outFile) {
    ifstream in(vttPath);
    if (!in.is_open()) return false;

    ofstream out(outFile);
    if (!out.is_open()) return false;

    unordered_set<string> seen;
    regex tagRegex("<[^>]*>");
    string line;

    while (getline(in, line)) {
        if (line.empty() || isdigit(static_cast<unsigned char>(line[0])) ||
            line.rfind("WEBVTT", 0) == 0 || line.rfind("Kind:", 0) == 0 ||
            line.rfind("Language:", 0) == 0) {
            continue;
        }

        line = regex_replace(line, tagRegex, "");
        if (!line.empty() && seen.insert(line).second) {
            out << line << '\n';
        }
    }
    return true;
}

// Fetches subtitles via yt-dlp and stores in outputPath
bool transcribeVideo(const string& videoUrl, const string& outputPath = "transcript.txt") {
    string tempPrefix = "sub_temp";

    string cmd = "yt-dlp --quiet --skip-download --write-subs --write-auto-subs "
                 "--sub-langs \"en.*\" -o \"" + tempPrefix + ".%(ext)s\" \"" + videoUrl + "\"";
    system(cmd.c_str());

    string vttFile;
    for (const auto& entry : fs::directory_iterator(".")) {
        string name = entry.path().filename().string();
        if (name.rfind(tempPrefix, 0) == 0 && entry.path().extension() == ".vtt") {
            vttFile = name;
            break;
        }
    }

    if (!vttFile.empty() && cleanVttToFile(vttFile, outputPath)) {
        fs::remove(vttFile);
        return true;
    }

    if (!vttFile.empty()) {
        fs::remove(vttFile);
    }

    return false;
}

int main() {
    string Url = "";
    cin >> Url;

    if (isYouTubeVideoAvailable(Url)) {
        if (transcribeVideo(Url, "transcript.txt")) {
            cout << "Transcript saved to transcript.txt\n";
        } else {
            cerr << "Failed to transcribe video (no subtitles available).\n";
        }
    } else {
        cerr << "Invalid or unavailable YouTube URL.\n";
    }

    return 0;
}