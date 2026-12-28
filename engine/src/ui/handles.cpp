#include "conjure/ui/handles.h"

namespace conjure::ui {

    std::string_view ui_error_name(ui_error code) noexcept {
        switch (code) {
            case ui_error::NONE:
                return "NONE";
            case ui_error::INSTANCE_NOT_ALIVE:
                return "INSTANCE_NOT_ALIVE";
            case ui_error::ELEMENT_NOT_ALIVE:
                return "ELEMENT_NOT_ALIVE";
            case ui_error::CONTEXT_NOT_FOUND:
                return "CONTEXT_NOT_FOUND";
            case ui_error::ALREADY_REGISTERED:
                return "ALREADY_REGISTERED";
            case ui_error::READ_ONLY:
                return "READ_ONLY";
            case ui_error::KIND_MISMATCH:
                return "KIND_MISMATCH";
            case ui_error::CONTRACT_MISMATCH:
                return "CONTRACT_MISMATCH";
            case ui_error::UNKNOWN_MEMBER:
                return "UNKNOWN_MEMBER";
            case ui_error::WRONG_THREAD:
                return "WRONG_THREAD";
            case ui_error::LIMIT_REACHED:
                return "LIMIT_REACHED";
            case ui_error::NOT_YET_SUPPORTED:
                return "NOT_YET_SUPPORTED";
            case ui_error::DOCUMENT_INVALID:
                return "DOCUMENT_INVALID";
            case ui_error::QUEUE_FULL:
                return "QUEUE_FULL";
            case ui_error::NOT_EXPOSED:
                return "NOT_EXPOSED";
            case ui_error::BINDING_OWNED:
                return "BINDING_OWNED";
            case ui_error::WRONG_PRESENTATION:
                return "WRONG_PRESENTATION";
            case ui_error::ALREADY_PRESENTED:
                return "ALREADY_PRESENTED";
            case ui_error::COUNT:
                break;
        }
        return "";
    }
}
