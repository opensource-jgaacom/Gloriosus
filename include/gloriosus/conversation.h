#pragma once

#include "assistant.h"
#include "content.h"
#include "inferenceoptions.h"
#include "prompt.h"
#include "tools.h"

#include <chrono>

namespace gloriosus {

inline constexpr std::chrono::seconds default_http_timeout{300};
inline constexpr std::chrono::seconds max_inference_timeout{3600};

/** Missing values inherit the profile. A zero answer timeout disables the overall deadline. */
struct InferenceTimeouts {
    std::optional<std::chrono::seconds> http;
    std::optional<std::chrono::seconds> answer;
};

/** @brief Backend-authorized conversation defaults. */
struct ConversationOptions {
    QString title;
    std::optional<ModelId> model;
    StoragePolicy storage = StoragePolicy::Persistent;
    bool allowExternalTransfer = false; ///< A request, not an authorization grant.
    InferenceOptions defaults;
    InferenceTimeouts timeouts;
    QString root_prompt; ///< User template, never expanded runtime text.
    PromptMode prompt_mode = PromptMode::Inherit;
    std::optional<quint64> context_tokens;
    assistant::AssistantId assistant; ///< Unset on creation selects the profile default.
};

struct ConversationSummary {
    ConversationId id;
    ConversationOptions options;
    qint64 updated_at = 0; ///< UTC Unix milliseconds.
    std::optional<ModelId> last_model; ///< Model resolved for the most recently accepted turn.

    /** @brief Explicit choice, or the remembered model for a saved chat. */
    [[nodiscard]] std::optional<ModelId> selectedModel() const
    {
        if (options.model)
            return options.model;
        return options.storage == StoragePolicy::Persistent ? last_model : std::nullopt;
    }
};

/** Application metadata only. Never encoded as model context. */
struct RetentionMarker {
    QStringList providers;
    ToolResult::Status status;
    ContentRetention retention;
    bool derived_answer = false;
};

struct ConversationExecution {
    ExecutionId id;
    MessageId reply;
    std::optional<Outcome> outcome; ///< Absent while the backend owns active work.
    bool cancellation_requested = false;
    QString detail; ///< Safe status or diagnostic for the transcript.
    std::vector<ToolRound> tool_rounds;
    ContentPolicy reply_policy;
    std::vector<RetentionMarker> retention_markers;
};

struct Conversation {
    ConversationSummary summary;
    std::vector<Message> messages;
    std::vector<ConversationExecution> executions;
};

/** @brief User message submission, optionally selecting a different model. */
struct SubmitMessage {
    std::vector<Content> content;
    std::optional<ModelId> model;
    InferenceOptions options;
    std::optional<ModelId> fallback_model; ///< Last-used model, only when no explicit or preferred model exists.
};

} // namespace gloriosus
