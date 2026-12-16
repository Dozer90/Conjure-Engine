#include "conjure/ui/instance.h"

namespace conjure::ui {

    ui_instance::ui_instance(context_id context, const instance_desc &desc) :
        mStore(desc.members),
        mDocument(desc.document),
        mContractHash(desc.contractHash),
        mContext(context) {}

    ui_instance::~ui_instance() = default;
}
