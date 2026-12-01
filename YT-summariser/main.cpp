#include <iostream>
#include <String>
using namespace std;
#include <regex>
#include <curl/curl.h>
//Returns whether given link is actually a youtube link.
bool isValidYouTubeFormat(const std::string& url) {
    
    const std::regex ytRegex(
        R"(^(https?:\/\/)?(www\.|m\.)?(youtube\.com\/(watch\?v=|shorts\/|embed\/)|youtu\.be\/)[a-zA-Z0-9_-]{11}(&.*|\?.*)?$)"
    );
    return std::regex_match(url, ytRegex);
}
//Checks For link validity

bool isYouTubeVideoAvailable(const std::string& videoUrl) {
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

    std::string oembedUrl = "https://youtube.com" + std::string(encodedUrl) + "&format=json";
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

int main(){
    string Url = "";

    cin >> Url;

    if isYouTubeVideoAvailable(Url){
        //call transcripbot
    }


}