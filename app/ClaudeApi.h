#pragma once
// API Mode: with the user's own Anthropic API key, Crucible asks Claude itself (the review after MASTER, a review on
// REVIEW, reference suggestions on SUGGEST) instead of leaving a request for the Claude app to pick up. A review
// comes back with its changes, which Crucible makes (see DawView::apiReview). Without a key
// nothing changes: the request is copied to paste into Claude.
#include "Targets.h"

namespace cdd
{
struct ClaudeApi
{
    static inline const char* models[] { "claude-opus-5-5", "claude-sonnet-5-5", "claude-haiku-5-5" };
    static inline const char* modelNames[] { "Claude Opus 5.5 (best)", "Claude Sonnet 5.5", "Claude Haiku 5.5 (quickest)" };

    /** The key, kept in Crucible's settings on this computer (blank: API Mode off). */
    static juce::String key()   { return Targets::openSettings()->getValue ("claudeApiKey"); }
    /** API Mode is on when there's a key and the mode is API (the Mix menu switches between API and Desktop;
        the key stays either way). */
    static bool hasKey()        { return key().isNotEmpty(); }
    static bool on()            { return hasKey() && Targets::openSettings()->getBoolValue ("claudeApiMode", true); }
    static void setMode (bool api) { auto s = Targets::openSettings(); s->setValue ("claudeApiMode", api); s->saveIfNeeded(); }
    static void setKey (const juce::String& k)
    {
        auto s = Targets::openSettings();
        if (k.trim().isEmpty()) s->removeValue ("claudeApiKey"); else s->setValue ("claudeApiKey", k.trim());
        s->saveIfNeeded();
    }
    static juce::String model() { return Targets::openSettings()->getValue ("claudeModel", models[0]); }
    static void setModel (const juce::String& m) { auto s = Targets::openSettings(); s->setValue ("claudeModel", m); s->saveIfNeeded(); }

    /** For the tests: answers in Claude's place (nothing is sent). */
    static inline std::function<juce::String (const juce::String&, const juce::String&)> answerInstead;
    /** One question to Claude: the reply's text. Blocking (call it off the message thread); throws with a plain reason. */
    static juce::String ask (const juce::String& system, const juce::String& user, bool webSearch, int maxTokens = 4000)
    {
        if (answerInstead) return answerInstead (system, user);
        auto body = new juce::DynamicObject();
        juce::var b (body);
        body->setProperty ("model", model());
        body->setProperty ("max_tokens", maxTokens);
        body->setProperty ("system", system);
        auto msg = new juce::DynamicObject();
        msg->setProperty ("role", "user");
        msg->setProperty ("content", user);
        body->setProperty ("messages", juce::Array<juce::var> { juce::var (msg) });
        if (webSearch)
        {   // to check that the songs it names exist
            auto tool = new juce::DynamicObject();
            tool->setProperty ("type", "web_search_20250305");
            tool->setProperty ("name", "web_search");
            tool->setProperty ("max_uses", 5);
            body->setProperty ("tools", juce::Array<juce::var> { juce::var (tool) });
        }
        int status = 0;
        const auto reply = post (juce::JSON::toString (b, true), status);
        auto r = juce::JSON::parse (reply);
        if (status != 200)
        {
            const auto why = r["error"]["message"].toString();
            if (webSearch && why.containsIgnoreCase ("tool")) return ask (system, user, false, maxTokens);   // no web search on this key: answer without it
            throw std::runtime_error ((status == 401 ? juce::String ("The API key wasn't accepted")
                                                     : "Claude's API answered " + juce::String (status)) .toStdString()
                                      + (why.isNotEmpty() ? (": " + why).toStdString() : std::string()));
        }
        juce::String text;
        if (auto* content = r["content"].getArray())
            for (auto& c : *content) if (c["type"].toString() == "text") text << c["text"].toString();
        if (text.isEmpty()) throw std::runtime_error ("Claude's answer was empty");
        return text;
    }
    /** The JSON object in a reply (it may come with words around it). */
    static juce::var jsonIn (const juce::String& text)
    {
        const int a = text.indexOfChar ('{'), b = text.lastIndexOfChar ('}');
        if (a < 0 || b <= a) return {};
        return juce::JSON::parse (text.substring (a, b + 1));
    }

private:
    static juce::String post (const juce::String& json, int& status)
    {
        juce::URL url ("https://api.anthropic.com/v1/messages");
        url = url.withPOSTData (json);
        const juce::String headers = "x-api-key: " + key() + "\r\nanthropic-version: 2023-06-01\r\ncontent-type: application/json";
        auto opts = juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inPostData)
                        .withExtraHeaders (headers).withConnectionTimeoutMs (300000).withStatusCode (&status);
        auto in = url.createInputStream (opts);
        if (in == nullptr) throw std::runtime_error ("Claude's API couldn't be reached (check the internet connection)");
        return in->readEntireStreamAsString();
    }
};
} // namespace cdd
