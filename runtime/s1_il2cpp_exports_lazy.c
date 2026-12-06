/* Clean-room Unity 2022.3 IL2CPP C API export trampolines (Lazy JIT edition).
 * Contains ONLY standard Unity il2cpp_* symbol names — ZERO hardcoded RVAs.
 * Actual guest function addresses are resolved dynamically from the user-supplied
 * GameAssembly.dll PE Export Directory at runtime.
 */
#include "s1_runtime.h"
#include <stdint.h>

extern uint64_t s1_il2cpp_trampoline_dyn(const char *sym,
    uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5);

__attribute__((visibility("default"))) uint64_t il2cpp_add_internal_call(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_add_internal_call", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_alloc(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_alloc", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_allocation_granularity(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_allocation_granularity", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_array_class_get(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_array_class_get", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_array_element_size(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_array_element_size", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_array_get_byte_length(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_array_get_byte_length", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_array_length(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_array_length", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_array_new(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_array_new", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_array_new_full(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_array_new_full", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_array_new_specific(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_array_new_specific", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_array_object_header_size(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_array_object_header_size", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_assembly_get_image(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_assembly_get_image", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_bounded_array_class_get(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_bounded_array_class_get", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_capture_memory_snapshot(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_capture_memory_snapshot", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_array_element_size(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_array_element_size", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_enum_basetype(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_enum_basetype", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_for_each(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_for_each", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_from_il2cpp_type(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_from_il2cpp_type", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_from_name(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_from_name", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_from_system_type(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_from_system_type", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_from_type(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_from_type", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_assemblyname(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_assemblyname", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_bitmap(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_bitmap", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_bitmap_size(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_bitmap_size", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_data_size(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_data_size", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_declaring_type(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_declaring_type", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_element_class(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_element_class", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_events(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_events", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_field_from_name(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_field_from_name", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_fields(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_fields", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_flags(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_flags", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_image(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_image", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_interfaces(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_interfaces", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_method_from_name(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_method_from_name", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_methods(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_methods", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_name(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_name", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_namespace(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_namespace", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_nested_types(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_nested_types", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_parent(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_parent", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_properties(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_properties", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_property_from_name(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_property_from_name", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_rank(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_rank", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_static_field_data(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_static_field_data", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_type(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_type", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_type_token(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_type_token", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_get_userdata_offset(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_get_userdata_offset", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_has_attribute(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_has_attribute", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_has_parent(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_has_parent", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_has_references(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_has_references", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_instance_size(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_instance_size", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_is_abstract(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_is_abstract", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_is_assignable_from(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_is_assignable_from", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_is_blittable(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_is_blittable", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_is_enum(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_is_enum", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_is_generic(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_is_generic", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_is_inflated(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_is_inflated", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_is_inited(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_is_inited", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_is_interface(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_is_interface", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_is_subclass_of(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_is_subclass_of", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_is_valuetype(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_is_valuetype", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_num_fields(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_num_fields", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_set_userdata(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_set_userdata", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_class_value_size(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_class_value_size", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_current_thread_get_frame_at(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_current_thread_get_frame_at", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_current_thread_get_stack_depth(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_current_thread_get_stack_depth", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_current_thread_get_top_frame(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_current_thread_get_top_frame", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_current_thread_walk_frame_stack(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_current_thread_walk_frame_stack", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_custom_attrs_construct(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_custom_attrs_construct", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_custom_attrs_free(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_custom_attrs_free", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_custom_attrs_from_class(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_custom_attrs_from_class", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_custom_attrs_from_field(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_custom_attrs_from_field", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_custom_attrs_from_method(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_custom_attrs_from_method", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_custom_attrs_get_attr(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_custom_attrs_get_attr", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_custom_attrs_has_attr(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_custom_attrs_has_attr", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_debug_get_method_info(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_debug_get_method_info", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_debugger_set_agent_options(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_debugger_set_agent_options", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_domain_assembly_open(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_domain_assembly_open", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_domain_get(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_domain_get", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_domain_get_assemblies(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_domain_get_assemblies", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_exception_from_name_msg(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_exception_from_name_msg", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_field_get_flags(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_field_get_flags", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_field_get_name(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_field_get_name", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_field_get_offset(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_field_get_offset", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_field_get_parent(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_field_get_parent", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_field_get_type(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_field_get_type", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_field_get_value(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_field_get_value", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_field_get_value_object(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_field_get_value_object", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_field_has_attribute(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_field_has_attribute", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_field_is_literal(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_field_is_literal", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_field_set_value(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_field_set_value", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_field_set_value_object(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_field_set_value_object", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_field_static_get_value(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_field_static_get_value", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_field_static_set_value(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_field_static_set_value", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_format_exception(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_format_exception", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_format_stack_trace(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_format_stack_trace", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_free(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_free", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_free_captured_memory_snapshot(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_free_captured_memory_snapshot", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gc_alloc_fixed(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gc_alloc_fixed", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gc_collect(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gc_collect", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gc_collect_a_little(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gc_collect_a_little", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gc_disable(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gc_disable", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gc_enable(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gc_enable", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gc_foreach_heap(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gc_foreach_heap", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gc_free_fixed(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gc_free_fixed", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gc_get_heap_size(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gc_get_heap_size", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gc_get_max_time_slice_ns(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gc_get_max_time_slice_ns", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gc_get_used_size(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gc_get_used_size", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gc_has_strict_wbarriers(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gc_has_strict_wbarriers", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gc_is_disabled(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gc_is_disabled", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gc_is_incremental(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gc_is_incremental", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gc_set_external_allocation_tracker(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gc_set_external_allocation_tracker", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gc_set_external_wbarrier_tracker(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gc_set_external_wbarrier_tracker", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gc_set_max_time_slice_ns(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gc_set_max_time_slice_ns", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gc_set_mode(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gc_set_mode", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gc_start_incremental_collection(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gc_start_incremental_collection", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gc_wbarrier_set_field(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gc_wbarrier_set_field", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gchandle_foreach_get_target(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gchandle_foreach_get_target", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gchandle_free(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gchandle_free", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gchandle_get_target(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gchandle_get_target", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gchandle_new(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gchandle_new", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_gchandle_new_weakref(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_gchandle_new_weakref", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_get_corlib(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_get_corlib", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_get_exception_argument_null(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_get_exception_argument_null", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_image_get_assembly(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_image_get_assembly", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_image_get_class(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_image_get_class", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_image_get_class_count(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_image_get_class_count", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_image_get_entry_point(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_image_get_entry_point", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_image_get_filename(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_image_get_filename", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_image_get_name(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_image_get_name", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_init(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_init", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_init_utf16(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_init_utf16", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_is_debugger_attached(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_is_debugger_attached", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_is_vm_thread(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_is_vm_thread", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_memory_pool_get_region_size(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_memory_pool_get_region_size", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_memory_pool_set_region_size(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_memory_pool_set_region_size", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_method_get_class(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_method_get_class", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_method_get_declaring_type(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_method_get_declaring_type", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_method_get_flags(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_method_get_flags", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_method_get_from_reflection(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_method_get_from_reflection", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_method_get_name(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_method_get_name", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_method_get_object(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_method_get_object", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_method_get_param(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_method_get_param", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_method_get_param_count(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_method_get_param_count", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_method_get_param_name(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_method_get_param_name", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_method_get_return_type(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_method_get_return_type", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_method_get_token(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_method_get_token", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_method_has_attribute(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_method_has_attribute", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_method_is_generic(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_method_is_generic", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_method_is_inflated(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_method_is_inflated", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_method_is_instance(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_method_is_instance", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_monitor_enter(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_monitor_enter", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_monitor_exit(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_monitor_exit", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_monitor_pulse(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_monitor_pulse", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_monitor_pulse_all(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_monitor_pulse_all", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_monitor_try_enter(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_monitor_try_enter", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_monitor_try_wait(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_monitor_try_wait", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_monitor_wait(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_monitor_wait", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_native_stack_trace(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_native_stack_trace", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_object_get_class(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_object_get_class", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_object_get_size(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_object_get_size", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_object_get_virtual_method(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_object_get_virtual_method", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_object_header_size(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_object_header_size", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_object_new(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_object_new", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_object_unbox(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_object_unbox", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_offset_of_array_bounds_in_array_object_header(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_offset_of_array_bounds_in_array_object_header", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_offset_of_array_length_in_array_object_header(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_offset_of_array_length_in_array_object_header", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_override_stack_backtrace(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_override_stack_backtrace", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_profiler_install(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_profiler_install", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_profiler_install_allocation(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_profiler_install_allocation", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_profiler_install_enter_leave(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_profiler_install_enter_leave", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_profiler_install_fileio(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_profiler_install_fileio", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_profiler_install_gc(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_profiler_install_gc", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_profiler_install_thread(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_profiler_install_thread", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_profiler_set_events(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_profiler_set_events", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_property_get_flags(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_property_get_flags", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_property_get_get_method(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_property_get_get_method", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_property_get_name(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_property_get_name", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_property_get_parent(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_property_get_parent", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_property_get_set_method(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_property_get_set_method", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_raise_exception(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_raise_exception", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_register_debugger_agent_transport(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_register_debugger_agent_transport", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_register_log_callback(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_register_log_callback", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_resolve_icall(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_resolve_icall", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_runtime_class_init(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_runtime_class_init", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_runtime_invoke(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_runtime_invoke", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_runtime_invoke_convert_args(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_runtime_invoke_convert_args", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_runtime_object_init(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_runtime_object_init", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_runtime_object_init_exception(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_runtime_object_init_exception", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_runtime_unhandled_exception_policy_set(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_runtime_unhandled_exception_policy_set", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_set_commandline_arguments(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_set_commandline_arguments", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_set_commandline_arguments_utf16(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_set_commandline_arguments_utf16", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_set_config(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_set_config", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_set_config_dir(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_set_config_dir", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_set_config_utf16(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_set_config_utf16", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_set_data_dir(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_set_data_dir", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_set_default_thread_affinity(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_set_default_thread_affinity", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_set_find_plugin_callback(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_set_find_plugin_callback", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_set_memory_callbacks(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_set_memory_callbacks", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_set_temp_dir(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_set_temp_dir", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_shutdown(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_shutdown", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_start_gc_world(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_start_gc_world", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_stats_dump_to_file(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_stats_dump_to_file", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_stats_get_value(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_stats_get_value", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_stop_gc_world(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_stop_gc_world", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_string_chars(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_string_chars", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_string_intern(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_string_intern", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_string_is_interned(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_string_is_interned", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_string_length(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_string_length", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_string_new(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_string_new", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_string_new_len(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_string_new_len", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_string_new_utf16(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_string_new_utf16", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_string_new_wrapper(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_string_new_wrapper", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_thread_attach(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_thread_attach", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_thread_current(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_thread_current", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_thread_detach(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_thread_detach", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_thread_get_all_attached_threads(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_thread_get_all_attached_threads", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_thread_get_frame_at(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_thread_get_frame_at", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_thread_get_stack_depth(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_thread_get_stack_depth", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_thread_get_top_frame(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_thread_get_top_frame", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_thread_walk_frame_stack(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_thread_walk_frame_stack", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_type_equals(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_type_equals", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_type_get_assembly_qualified_name(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_type_get_assembly_qualified_name", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_type_get_attrs(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_type_get_attrs", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_type_get_class_or_element_class(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_type_get_class_or_element_class", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_type_get_name(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_type_get_name", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_type_get_name_chunked(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_type_get_name_chunked", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_type_get_object(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_type_get_object", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_type_get_reflection_name(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_type_get_reflection_name", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_type_get_type(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_type_get_type", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_type_is_byref(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_type_is_byref", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_type_is_pointer_type(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_type_is_pointer_type", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_type_is_static(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_type_is_static", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_unhandled_exception(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_unhandled_exception", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_unity_install_unitytls_interface(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_unity_install_unitytls_interface", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_unity_liveness_allocate_struct(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_unity_liveness_allocate_struct", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_unity_liveness_calculation_from_root(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_unity_liveness_calculation_from_root", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_unity_liveness_calculation_from_statics(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_unity_liveness_calculation_from_statics", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_unity_liveness_finalize(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_unity_liveness_finalize", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_unity_liveness_free_struct(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_unity_liveness_free_struct", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_unity_set_android_network_up_state_func(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_unity_set_android_network_up_state_func", a0, a1, a2, a3, a4, a5);
}
__attribute__((visibility("default"))) uint64_t il2cpp_value_box(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    return s1_il2cpp_trampoline_dyn("il2cpp_value_box", a0, a1, a2, a3, a4, a5);
}
