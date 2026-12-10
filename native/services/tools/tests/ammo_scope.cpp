// SPDX-License-Identifier: MIT
#define main scope_boundary_fixture
#include "presentation_api.cpp"
#undef main
static bool inherited_policy;
static void KILN_CALL scope_original(SelectorGroup*,void*,void*,void*,void*,void*) {inherited_policy=kiln_tools_active_policy()!=nullptr;}
int main() {
    ammo_finalizer_game=&scope_original;
    KilnToolPolicyView add{};add.size=sizeof add;add.mode=KILN_TOOL_POLICY_ADD;
    {
        kt::ToolPolicyScope outer(add);const auto* pinned=kiln_tools_active_policy();CHECK(pinned);
        ammo_finalizer_call(nullptr,nullptr,nullptr,nullptr,nullptr,nullptr);
        CHECK(!inherited_policy&&kiln_tools_active_policy()==pinned);
    }
    std::cout<<"ammo finalizer scope: "<<checks<<" checks passed\n";
}
