#include "editor/core/game_ui/game_ui_codegen.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/core/error.h"
#include "conjure/core/native_path.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/engine/project.h"
#include "conjure/engine/project_scripts.h"
#include "conjure/ui/contract.h"
#include "conjure/ui/handles.h"
#include "conjure/ui/ui_document.h"
#include "conjure/ui/value.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <system_error>
#include <utility>

namespace conjure::editor::game_ui {

    namespace {
        constexpr std::string_view ASSETS_MOUNT_NAME = "assets";
        constexpr std::string_view MANIFEST_FORMAT = "conjure.ui_contracts";
        constexpr u32 MANIFEST_VERSION = 1;
        constexpr std::string_view INSTANCES_RECEIVER = "instances";

        // Names a project contract cannot take: the UI library's namespace, and the generated files and types it
        // would clash with (a contract's facade is written to <Name>.g.cs in the project's root namespace).
        constexpr std::array<std::string_view, 5> RESERVED_CONTRACT_NAMES = {
            "UiLibrary",
            "UiInstances",
            "GlobalUsings",
            "UiProfiles",
            "GeneratedUiInstances"
        };

        // The namespaces the project's scripts name, and the Conjure SDK's public top-level non-generic types
        // (Conjure.Managed and Conjure.Ui, every namespace). A facade is a type in the project's root namespace, which
        // wins over a using directive: a contract named Log would turn every Log.Info call of the project's scripts in
        // that namespace into an error (CS0117), and make the name ambiguous in other namespaces (CS0104). C# looks a
        // type up by its name and arity, so a facade hides no generic type (AssetRef<T> stays usable beside a facade
        // named AssetRef). A test holds this list to docs/generated/csharp_api.json.
        constexpr std::array<std::string_view, 2> SCRIPT_NAMESPACES = {"Conjure", "System"};
        constexpr auto SDK_TYPE_NAMES = std::to_array<std::string_view>({
            "Conjure.AntiAliasingSettings", "Conjure.Application", "Conjure.AssetId", "Conjure.AssetLoadPriority",
            "Conjure.AssetState", "Conjure.Audio", "Conjure.AudioClipAsset", "Conjure.AudioSource",
            "Conjure.ButtonAction", "Conjure.Camera", "Conjure.CategoryAttribute", "Conjure.CharacterController",
            "Conjure.Collision",
            "Conjure.CollisionMeshAsset", "Conjure.Color", "Conjure.Components.AgxLook",
            "Conjure.Components.AttenuationModel", "Conjure.Components.AudioListenerData",
            "Conjure.Components.AudioPlaybackRequest", "Conjure.Components.AudioSourceData",
            "Conjure.Components.BoxColliderData", "Conjure.Components.CameraData", "Conjure.Components.CameraSettings",
            "Conjure.Components.CapsuleColliderData", "Conjure.Components.CharacterControllerData",
            "Conjure.Components.CharacterFlags", "Conjure.Components.ConvexColliderData", "Conjure.Components.Disabled",
            "Conjure.Components.EntityGuid", "Conjure.Components.EntityHandle", "Conjure.Components.ExposureMode",
            "Conjure.Components.GroundState", "Conjure.Components.Inactive", "Conjure.Components.InterpolatedTransform",
            "Conjure.Components.JointBody", "Conjure.Components.JointData", "Conjure.Components.JointDrive",
            "Conjure.Components.JointKind",
            "Conjure.Components.Layer", "Conjure.Components.Light", "Conjure.Components.LightAttenuation",
            "Conjure.Components.LightData", "Conjure.Components.LightType", "Conjure.Components.LocalTransform",
            "Conjure.Components.MeshColliderData",
            "Conjure.Components.MotionType", "Conjure.Components.MovingPlatformData", "Conjure.Components.Name",
            "Conjure.Components.NativeBool",
            "Conjure.Components.Parent", "Conjure.Components.PhysicsMaterialData", "Conjure.Components.PlatformLeave",
            "Conjure.Components.PostProcessData",
            "Conjure.Components.PostProcessSettings", "Conjure.Components.PostProcessVolumeData",
            "Conjure.Components.PrefabInstance",
            "Conjure.Components.ProjectionType", "Conjure.Components.RenderSettingsData",
            "Conjure.Components.RigidBodyData", "Conjure.Components.RigidBodyFlags", "Conjure.Components.ShadowFilter",
            "Conjure.Components.ShadowSettings", "Conjure.Components.Skylight", "Conjure.Components.SlotKey",
            "Conjure.Components.SourceHandle",
            "Conjure.Components.SphereColliderData", "Conjure.Components.Sprite", "Conjure.Components.SpriteSpace",
            "Conjure.Components.SsaoSettings", "Conjure.Components.StringId", "Conjure.Components.Tag",
            "Conjure.Components.TonemapOperator", "Conjure.Components.TransformDirty", "Conjure.Components.VoiceId",
            "Conjure.Components.VolumeShape", "Conjure.Components.WorldTransform",
            "Conjure.CursorMode", "Conjure.Diagnostics", "Conjure.Dod.ChunkView",
            "Conjure.Dod.ComponentQuery", "Conjure.Dod.QueryExclude", "Conjure.Dod.QueryReadOnly", "Conjure.Ease",
            "Conjure.EcsComponentAttribute", "Conjure.EnginePhase", "Conjure.Entity", "Conjure.EnvironmentAsset",
            "Conjure.FaultCounters", "Conjure.ForceMode", "Conjure.FrameStats", "Conjure.GameWindow",
            "Conjure.GamepadAxis", "Conjure.GamepadButton", "Conjure.HideInInspectorAttribute", "Conjure.IAssetRef",
            "Conjure.IAssetType", "Conjure.IComponent", "Conjure.Input", "Conjure.Interop.AssetNotLoadedException",
            "Conjure.Interop.BindingStatus", "Conjure.Interop.ConjureNativeException",
            "Conjure.Interop.EntityNotAliveException", "Conjure.Interop.NativeFunction", "Conjure.Interop.ScriptPhase",
            "Conjure.Interop.UuidData", "Conjure.Key", "Conjure.LayerMask", "Conjure.Log", "Conjure.MaterialAsset",
            "Conjure.MeshAsset", "Conjure.MeshRenderer", "Conjure.ModelAsset", "Conjure.ModuleInfo",
            "Conjure.ModuleKind", "Conjure.ModuleState", "Conjure.Modules", "Conjure.MouseButton",
            "Conjure.NativeComponentAttribute", "Conjure.NativeStructAttribute", "Conjure.PhaseIndexSet",
            "Conjure.Physics", "Conjure.PostAntiAliasing",
            "Conjure.Prefab", "Conjure.PrefabAsset", "Conjure.QueryFlags", "Conjure.RangeAttribute", "Conjure.Ray",
            "Conjure.RaycastHit", "Conjure.RenderSettings", "Conjure.RenderSettingsSource", "Conjure.Rendering",
            "Conjure.ResolvedRenderSettings", "Conjure.Rigidbody", "Conjure.Rng", "Conjure.Save", "Conjure.Scene",
            "Conjure.SceneLoad",
            "Conjure.SceneAsset", "Conjure.Screen", "Conjure.ScriptBehaviour", "Conjure.SerializeFieldAttribute",
            "Conjure.SpawnOptions", "Conjure.TextureAsset", "Conjure.Time", "Conjure.Timer", "Conjure.TooltipAttribute",
            "Conjure.Transform", "Conjure.TransformData", "Conjure.UI", "Conjure.UiChangeMethod",
            "Conjure.UiContractMismatchException", "Conjure.UiEventInfo", "Conjure.UiInstance",
            "Conjure.UiInstanceNotAliveException", "Conjure.UiInstances", "Conjure.UiReadOnlyException",
            "Conjure.UiSubscription", "Conjure.Components.OneWayFace",
            "Conjure.Components.SpriteAnimationData",
            "Conjure.SpriteAnimation",
            "Conjure.SpriteFrame",
            "Conjure.Components.ParticleEmitter",
            "Conjure.Particles",
            "Conjure.Components.LinePoints",
            "Conjure.Components.LineData",
            "Conjure.Line",
            "Conjure.Components.TrailData",
            "Conjure.Trail"
        });

        // Names that cannot name the facade's file on Windows, whatever the extension.
        constexpr std::array<std::string_view, 22> WINDOWS_DEVICE_NAMES = {
            "CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7",
            "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"
        };

        // The members every facade declares or inherits from System.ValueType: a contract member of one of these
        // names would declare it twice (CS0102) or hide it (CS0108, an error under TreatWarningsAsErrors).
        constexpr std::array<std::string_view, 9> FACADE_MEMBER_NAMES = {
            "ContractHash", "Instance", "IsValid", "_instance", "Equals", "GetHashCode", "GetType", "ToString",
            "MemberwiseClone"
        };

        // The members of UiInstances a registration's extension property would never be reached past: the instance
        // member wins, and UI.Instances.<Name> names the method group instead.
        constexpr std::array<std::string_view, 5> INSTANCES_MEMBER_NAMES = {
            "Get", "Equals", "GetHashCode", "GetType", "ToString"
        };

        std::string ascii_lower(std::string_view text) {
            std::string lower(text);
            std::transform(lower.begin(), lower.end(), lower.begin(), [](char character) {
                return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
            });
            return lower;
        }

        std::string trim(std::string_view text) {
            const auto isSpace = [](char character) {
                return character == ' ' || character == '\t' || character == '\r' || character == '\n';
            };
            while (!text.empty() && isSpace(text.front())) {
                text.remove_prefix(1);
            }
            while (!text.empty() && isSpace(text.back())) {
                text.remove_suffix(1);
            }
            return std::string(text);
        }

        bool ends_with(std::string_view text, std::string_view suffix) {
            return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
        }

        bool is_namespace_name(std::string_view text) {
            if (text.empty()) {
                return false;
            }
            while (true) {
                const usize dot = text.find('.');
                if (!conjure::ui::is_registration_name(text.substr(0, dot))) {
                    return false;
                }
                if (dot == std::string_view::npos) {
                    return true;
                }
                text.remove_prefix(dot + 1);
            }
        }

        // UTF-8 with '/' separators: generic_string() converts through the ANSI code page on Windows and throws for a
        // name it cannot map.
        std::string display_path(const std::filesystem::path &path) {
            const std::u8string text = path.generic_u8string();
            return std::string(text.begin(), text.end());
        }

        // An asset path inside /// documentation text, which is XML.
        std::string xml_escape(std::string_view text) {
            std::string escaped = {};
            for (const char character : text) {
                switch (character) {
                    case '&':
                        escaped += "&amp;";
                        break;
                    case '<':
                        escaped += "&lt;";
                        break;
                    case '>':
                        escaped += "&gt;";
                        break;
                    default:
                        escaped += character;
                        break;
                }
            }
            return escaped;
        }

        bool is_owned_name(std::string_view name) {
            if (name.empty() || name.find_first_of("/\\:") != std::string_view::npos || name.front() == '.') {
                return false;
            }
            return name == MANIFEST_FILE_NAME || ends_with(name, GENERATED_SOURCE_SUFFIX);
        }

        /// <summary>
        /// True for a source this generator wrote: every one begins with these two lines.
        /// </summary>
        bool begins_with_own_lines(std::string_view text) {
            constexpr std::string_view FIRST = "// <auto-generated/>";
            constexpr std::string_view SECOND = "// Generated by conjure_editor";
            if (!text.starts_with(FIRST)) {
                return false;
            }
            text.remove_prefix(FIRST.size());
            text.remove_prefix(text.starts_with('\r') ? 1 : 0);
            return text.starts_with('\n') && text.substr(1).starts_with(SECOND);
        }

        conjure::ui::ui_diagnostic make_diagnostic(
          std::string_view code,
          std::string_view file,
          std::string pointer,
          std::string message
        ) {
            conjure::ui::ui_diagnostic diagnostic = {};
            diagnostic.code = std::string(code);
            diagnostic.file = std::string(file);
            diagnostic.pointer = std::move(pointer);
            diagnostic.message = std::move(message);
            return diagnostic;
        }

        core::error diagnostics_error(const std::vector<conjure::ui::ui_diagnostic> &diagnostics) {
            std::string text = {};
            for (const conjure::ui::ui_diagnostic &diagnostic : diagnostics) {
                if (!text.empty()) {
                    text += '\n';
                }
                // Line 0 is unknown: the generator's own checks have the pointer only.
                const std::string place = diagnostic.line == 0 ? diagnostic.file
                                                               : std::format("{}:{}", diagnostic.file, diagnostic.line);
                text += std::format(
                  "{}: {} at '{}': {}",
                  place,
                  diagnostic.code,
                  diagnostic.pointer,
                  diagnostic.message
                );
            }
            return core::make_error(conjure::ui::ui_error::DOCUMENT_INVALID, "{}", text);
        }

        struct codegen_contract {
            const ui_document_source *source = nullptr;
            conjure::ui::contract contract = {};
        };

        /// <summary>
        /// The C# type of a property and the UiInstance accessor suffix that reads and writes it ("Int32" for
        /// GetInt32 and SetInt32). Only the kinds a document of this version of the engine can declare are generated;
        /// the reader refuses the others.
        /// </summary>
        struct codegen_kind {
            std::string_view type = {};
            std::string_view accessor = {};
        };

        std::optional<codegen_kind> kind_of(conjure::ui::value_kind kind) {
            switch (kind) {
                case conjure::ui::value_kind::BOOL:
                    return codegen_kind{"bool", "Boolean"};
                case conjure::ui::value_kind::INT:
                    return codegen_kind{"int", "Int32"};
                case conjure::ui::value_kind::FLOAT:
                    return codegen_kind{"float", "Single"};
                case conjure::ui::value_kind::COLOUR:
                    return codegen_kind{"global::Conjure.Color", "Color"};
                case conjure::ui::value_kind::STRING:
                    return codegen_kind{"string", "String"};
                case conjure::ui::value_kind::ASSET:
                    return codegen_kind{"global::Conjure.AssetId", "Asset"};
                case conjure::ui::value_kind::ENUM:
                case conjure::ui::value_kind::LOCALISED_TEXT:
                case conjure::ui::value_kind::ID:
                case conjure::ui::value_kind::DATETIME:
                case conjure::ui::value_kind::ANCHOR:
                case conjure::ui::value_kind::RECORD:
                case conjure::ui::value_kind::LIST:
                case conjure::ui::value_kind::DURATION:
                    break;
            }
            return std::nullopt;
        }

        std::string_view direction_summary(conjure::ui::member_direction direction) {
            switch (direction) {
                case conjure::ui::member_direction::INPUT:
                    return "Written by Game code; the UI only reads it.";
                case conjure::ui::member_direction::OUTPUT:
                    return "Written by the UI; Game code only reads it.";
                case conjure::ui::member_direction::SHARED:
                    break;
            }
            return "Read and written by Game code and the UI.";
        }

        // The pointer of a contract member's name in its document ("/contract/properties/2/name"), or of its list
        // when the text does not show it.
        std::string member_pointer(std::string_view text, std::string_view list, std::string_view name) {
            const core::result<core::json::document> json = core::json::document::parse(text);
            if (json.has_value()) {
                const core::json::value members = json.value().root()["contract"][list];
                for (usize index = 0; index < members.size(); ++index) {
                    const core::json::value member = members[index]["name"];
                    if (member.is_string() && member.as_string() == name) {
                        return std::format("/contract/{}/{}/name", list, index);
                    }
                }
            }
            return std::format("/contract/{}", list);
        }

        // 'base' is the contract this one extends when it is generated too, and nullptr otherwise. What is wrong with
        // one of its members alone was said of it; a clash with a member or the name of this contract is this one's.
        void check_member_names(
          const codegen_contract &entry,
          const conjure::ui::contract *base,
          std::vector<conjure::ui::ui_diagnostic> &diagnostics
        ) {
            const conjure::ui::contract &contract = entry.contract;
            // A base's members come first among those of their sort.
            const usize baseProperties = base != nullptr ? base->properties.size() : 0;
            const usize baseEvents = base != nullptr ? base->events.size() : 0;
            const usize baseElements = base != nullptr ? base->elements.size() : 0;
            const ui_document_source &source = *entry.source;
            const auto report_at = [&](std::string pointer, std::string message) {
                diagnostics.push_back(make_diagnostic(
                  "UI_MEMBER_RESERVED_NAME",
                  source.assetPath,
                  std::move(pointer),
                  std::move(message)
                ));
            };
            const auto report = [&](std::string_view list, std::string_view name, std::string message) {
                report_at(member_pointer(source.text, list, name), std::move(message));
            };
            std::vector<std::string> argumentTypes = {};
            for (usize index = 0; index < contract.events.size(); ++index) {
                const conjure::ui::contract_event &event = contract.events[index];
                std::string argumentType = event.name + "Args";
                if (argumentType == contract.name) {
                    report_at(
                      index < baseEvents ? std::string("/contract/name")
                                         : member_pointer(source.text, "events", event.name),
                      std::format(
                        "the event '{}' generates the type {}, which is the contract's own name",
                        event.name,
                        argumentType
                      )
                    );
                }
                argumentTypes.push_back(std::move(argumentType));
            }
            // Reserve both names for every property now (7.7). Only FLOAT publishes them so far (8.2).
            // An inherited pair is checked only against names introduced here.
            for (usize index = 0; index < contract.properties.size(); ++index) {
                const auto &property = contract.properties[index];
                const std::string changed = property.name + "Changed";
                const std::string args = changed + "Args";
                const auto matches = [&](std::string_view name) { return name == changed || name == args; };
                const auto collision = [&](std::string_view list, std::string_view name, bool inherited) {
                    if (!matches(name)) {
                        return;
                    }
                    const std::string message = std::format("The change event for '{}' needs the name '{}'",
                      property.name, name);
                    if (!inherited) {
                        report(list, name, message);
                    } else if (index >= baseProperties) {
                        report("properties", property.name, message);
                    }
                };
                if (matches(contract.name)) {
                    report_at("/contract/name", std::format("The change event for '{}' needs a different contract name",
                      property.name));
                }
                for (usize other = 0; other < contract.properties.size(); ++other) {
                    collision("properties", contract.properties[other].name, other < baseProperties);
                }
                for (usize other = 0; other < contract.events.size(); ++other) {
                    collision("events", contract.events[other].name, other < baseEvents);
                }
            }
            const auto check = [&](std::string_view name, std::string_view list, bool inherited) {
                const auto argument = std::find(argumentTypes.begin(), argumentTypes.end(), name);
                if (inherited) {
                    // Only against what this contract adds.
                    const usize event = static_cast<usize>(argument - argumentTypes.begin());
                    if (argument != argumentTypes.end() && event >= baseEvents) {
                        report(
                          "events",
                          contract.events[event].name,
                          std::format(
                            "the event '{}' generates the type {}, which is the name of an inherited member",
                            contract.events[event].name,
                            name
                          )
                        );
                    }
                } else if (std::find(FACADE_MEMBER_NAMES.begin(), FACADE_MEMBER_NAMES.end(), name) !=
                           FACADE_MEMBER_NAMES.end()) {
                    report(
                      list,
                      name,
                      std::format("'{}' is a member every generated facade already has: rename the member", name)
                    );
                } else if (argument != argumentTypes.end()) {
                    report(
                      list,
                      name,
                      std::format(
                        "'{}' is the argument type of the event '{}': rename one of them",
                        name,
                        name.substr(0, name.size() - 4)
                      )
                    );
                }
            };
            for (usize index = 0; index < contract.properties.size(); ++index) {
                const conjure::ui::contract_property &property = contract.properties[index];
                const bool inherited = index < baseProperties;
                check(property.name, "properties", inherited);
                if (!inherited && !kind_of(property.kind).has_value()) {
                    // The runtime holds these kinds, so the property must not just be missing from the facade.
                    diagnostics.push_back(make_diagnostic(
                      "UI_SCHEMA",
                      source.assetPath,
                      member_pointer(source.text, "properties", property.name),
                      std::format("the C# generator cannot write the kind of the property '{}' yet", property.name)
                    ));
                }
            }
            for (usize index = 0; index < contract.events.size(); ++index) {
                check(contract.events[index].name, "events", index < baseEvents);
            }
            for (usize index = baseElements; index < contract.elements.size(); ++index) {
                const conjure::ui::contract_element &element = contract.elements[index];
                diagnostics.push_back(make_diagnostic(
                  "UI_SCHEMA",
                  source.assetPath,
                  member_pointer(source.text, "elements", element.name),
                  std::format("the C# generator cannot write the exposed element '{}' yet", element.name)
                ));
            }
        }

        std::string hash_literal(u64 hash) {
            return std::format("0x{:016X}", hash);
        }

        void append_property(
          std::string &out,
          const conjure::ui::contract_property &property,
          const codegen_kind &kind
        ) {
            out += std::format(
              "    /// <summary>\n"
              "    /// {}\n"
              "    /// </summary>\n",
              direction_summary(property.direction)
            );
            if (property.direction == conjure::ui::member_direction::OUTPUT) {
                out += std::format(
                  "    public {} {} => _instance.Get{}(ContractHash, {});\n\n",
                  kind.type,
                  property.name,
                  kind.accessor,
                  property.index
                );
                return;
            }
            out += std::format(
              "    public {0} {1}\n"
              "    {{\n"
              "        get => _instance.Get{2}(ContractHash, {3});\n"
              "        set => _instance.Set{2}(ContractHash, {3}, value);\n"
              "    }}\n"
              "\n",
              kind.type,
              property.name,
              kind.accessor,
              property.index
            );
        }

        void append_float_change(std::string &out, const conjure::ui::contract_property &property) {
            out += std::format(
              "    /// <summary>\n"
              "    /// Raised once when {0} publishes a new value.\n"
              "    /// </summary>\n"
              "    public global::Conjure.UiEvent<{0}ChangedArgs> {0}Changed => new(_instance, ContractHash, {1});\n"
              "\n"
              "    /// <summary>\n"
              "    /// What changed in {0} at publication.\n"
              "    /// </summary>\n"
              "    public readonly struct {0}ChangedArgs : global::Conjure.IUiEventArgs<{0}ChangedArgs>\n"
              "    {{\n"
              "        /// <summary>The instance, player, and cause of this change.</summary>\n"
              "        public readonly global::Conjure.UiEventInfo Info;\n"
              "\n"
              "        /// <summary>The value before publication.</summary>\n"
              "        public readonly float Previous;\n"
              "\n"
              "        /// <summary>The value that won this publication.</summary>\n"
              "        public readonly float Current;\n"
              "\n"
              "        /// <summary>How this change came about.</summary>\n"
              "        public global::Conjure.UiChangeMethod Method => Info.Method;\n"
              "\n"
              "        private {0}ChangedArgs(global::Conjure.UiEventInfo info, float previous, float current)\n"
              "        {{\n"
              "            Info = info;\n"
              "            Previous = previous;\n"
              "            Current = current;\n"
              "        }}\n"
              "\n"
              "        static {0}ChangedArgs global::Conjure.IUiEventArgs<{0}ChangedArgs>.Read(\n"
              "            global::Conjure.UiEventInfo info,\n"
              "            global::System.ReadOnlySpan<byte> payload\n"
              "        ) => new(info, global::System.BitConverter.ToSingle(payload),\n"
              "            global::System.BitConverter.ToSingle(payload[sizeof(float)..]));\n"
              "    }}\n\n",
              property.name,
              property.index
            );
        }

        void append_event_arguments(std::string &out, const conjure::ui::contract_event &event) {
            const std::string type = event.name + "Args";
            out += std::format(
              "\n"
              "    /// <summary>\n"
              "    /// What a {0} handler receives.\n"
              "    /// </summary>\n"
              "    public readonly struct {1} : global::Conjure.IUiEventArgs<{1}>\n"
              "    {{\n"
              "        /// <summary>\n"
              "        /// The context, player and instance of the occurrence.\n"
              "        /// </summary>\n"
              "        public readonly global::Conjure.UiEventInfo Info;\n"
              "\n"
              "        private {1}(global::Conjure.UiEventInfo info) => Info = info;\n"
              "\n"
              "        static {1} global::Conjure.IUiEventArgs<{1}>.Read(\n"
              "            global::Conjure.UiEventInfo info,\n"
              "            global::System.ReadOnlySpan<byte> payload\n"
              "        ) => new(info);\n"
              "    }}\n",
              event.name,
              type
            );
        }

        std::string facade_text(const codegen_contract &entry, std::string_view rootNamespace) {
            const conjure::ui::contract &contract = entry.contract;
            const std::string &name = contract.name;
            std::string out = std::format(
              "// <auto-generated/>\n"
              "// Generated by conjure_editor from {0}. Do not edit; edit the asset and save.\n"
              "#nullable enable\n"
              "\n"
              "namespace {1};\n"
              "\n"
              "/// <summary>\n"
              "/// The {2} contract of {4}.\n"
              "/// Writes are staged and published at the start of SYNC; reads see this frame's earlier writes.\n"
              "/// </summary>\n"
              "public readonly partial struct {2} : global::Conjure.IUiContract<{2}>\n"
              "{{\n"
              "    /// <summary>\n"
              "    /// The contract's hash. Every call passes it, so a facade older than its document fails with\n"
              "    /// CONTRACT_MISMATCH instead of reaching the wrong member.\n"
              "    /// </summary>\n"
              "    public const ulong ContractHash = {3}UL;\n"
              "\n"
              "    static ulong global::Conjure.IUiContract<{2}>.Hash => ContractHash;\n"
              "\n"
              "    static {2} global::Conjure.IUiContract<{2}>.Wrap(global::Conjure.UiInstance instance) =>\n"
              "        new(instance);\n"
              "\n"
              "    private readonly global::Conjure.UiInstance _instance;\n"
              "\n"
              "    private {2}(global::Conjure.UiInstance instance) => _instance = instance;\n"
              "\n"
              "    /// <summary>\n"
              "    /// The instance this facade reads and writes.\n"
              "    /// </summary>\n"
              "    public global::Conjure.UiInstance Instance => _instance;\n"
              "\n"
              "    /// <summary>\n"
              "    /// True while the instance is alive and its contract is this one. One native call; never throws.\n"
              "    /// </summary>\n"
              "    public bool IsValid => _instance.Matches(ContractHash);\n"
              "\n",
              entry.source->assetPath,
              rootNamespace,
              name,
              hash_literal(contract.hash),
              xml_escape(entry.source->assetPath)
            );
            for (const conjure::ui::contract_property &property : contract.properties) {
                // check_member_names refused every kind without a C# type, so none is skipped here.
                const std::optional<codegen_kind> kind = kind_of(property.kind);
                if (kind.has_value()) {
                    append_property(out, property, *kind);
                    if (property.kind == conjure::ui::value_kind::FLOAT) {
                        append_float_change(out, property);
                    }
                }
            }
            for (const conjure::ui::contract_event &event : contract.events) {
                out += std::format(
                  "    /// <summary>\n"
                  "    /// Raised when the UI emits {0}.\n"
                  "    /// </summary>\n"
                  "    public global::Conjure.UiEvent<{0}Args> {0} => new(_instance, ContractHash, {1});\n"
                  "\n",
                  event.name,
                  event.index
                );
            }
            // The blank line after the last member goes; the argument types follow, each after a blank line.
            out.pop_back();
            for (const conjure::ui::contract_event &event : contract.events) {
                append_event_arguments(out, event);
            }
            out += "}\n";
            return out;
        }

        std::string instances_text(
          const std::optional<ui_registry_source> &registry,
          const conjure::ui::registry_document &document,
          const std::map<std::string, const codegen_contract *> &byPath,
          std::string_view rootNamespace
        ) {
            std::string out = "// <auto-generated/>\n";
            if (registry.has_value()) {
                out += std::format(
                  "// Generated by conjure_editor from {}. Do not edit; edit the registry and save.\n",
                  registry->assetPath
                );
            } else {
                out += "// Generated by conjure_editor. The project names no UI registry. Do not edit.\n";
            }
            out += std::format(
              "#nullable enable\n"
              "\n"
              "namespace {};\n"
              "\n"
              "/// <summary>\n"
              "/// The instances of the project's UI registry, as UI.Instances.&lt;Name&gt;.\n"
              "/// </summary>\n"
              "public static class GeneratedUiInstances\n"
              "{{\n",
              rootNamespace
            );
            if (!document.instances.empty()) {
                out += std::format("    extension(global::Conjure.UiInstances {})\n    {{\n", INSTANCES_RECEIVER);
                bool first = true;
                for (const conjure::ui::registry_entry &entry : document.instances) {
                    const std::string &contract = byPath.at(entry.asset)->contract.name;
                    out += std::format(
                      "{0}"
                      "        /// <summary>\n"
                      "        /// The instance registered as {1} ({2}).\n"
                      "        /// </summary>\n"
                      "        public global::{3}.{4} {1} =>\n"
                      "            {5}.Get<global::{3}.{4}>(\"{1}\"u8);\n",
                      first ? "" : "\n",
                      entry.name,
                      xml_escape(entry.asset),
                      rootNamespace,
                      contract,
                      INSTANCES_RECEIVER
                    );
                    first = false;
                }
                out += "    }\n";
            }
            out += "}\n";
            return out;
        }

        std::string global_usings_text(std::string_view rootNamespace) {
            return std::format(
              "// <auto-generated/>\n"
              "// Generated by conjure_editor. Do not edit.\n"
              "\n"
              "global using {};\n",
              rootNamespace
            );
        }

        std::string manifest_text(const std::vector<codegen_contract> &contracts) {
            core::json::document manifest = core::json::document::object();
            manifest.set("format", MANIFEST_FORMAT);
            manifest.set("version", MANIFEST_VERSION);
            core::json::document list = core::json::document::array();
            for (const codegen_contract &entry : contracts) {
                list.push_back(core::json::object({
                  {"asset", entry.source->id.to_string()},
                  {"contract", entry.contract.name},
                  {"hash", hash_literal(entry.contract.hash)},
                  {"file", entry.contract.name + std::string(GENERATED_SOURCE_SUFFIX)}
                }));
            }
            manifest.set("contracts", list);
            return manifest.to_string(true) + "\n";
        }

        core::error io_failure(const std::filesystem::path &file, std::string_view what, std::string_view reason) {
            return core::make_error(
              core::error_code::IO_FAILURE,
              "cannot {} '{}': {}",
              what,
              display_path(file),
              reason
            );
        }

        core::result<std::optional<std::string>> read_state(const std::filesystem::path &file) {
            std::error_code error = {};
            const std::filesystem::file_status status = std::filesystem::symlink_status(core::native_path(file), error);
            if (status.type() == std::filesystem::file_type::not_found) {
                return std::optional<std::string>();
            }
            if (error) {
                // A file that may exist (access denied, say) is not "no file": undo would remove it.
                return io_failure(file, "read", core::system_error_message(error));
            }
            if (status.type() != std::filesystem::file_type::regular) {
                return io_failure(file, "read", "not a regular file");
            }
            std::ifstream input(core::native_path(file), std::ios::binary);
            if (!input.is_open()) {
                return io_failure(file, "read", "the file cannot be opened");
            }
            std::stringstream buffer = {};
            buffer << input.rdbuf();
            return std::optional<std::string>(buffer.str());
        }

        core::result<void> put_state(const std::filesystem::path &file, const std::optional<std::string> &text) {
            if (text.has_value()) {
                const core::result<void> written =
                  core::vfs::write_native_file_atomic(file, std::as_bytes(std::span(*text)));
                if (!written.has_value()) {
                    return io_failure(file, "write", written.get_error().message());
                }
                return core::result<void>::success();
            }
            std::error_code error = {};
            std::filesystem::remove(core::native_path(file), error);
            if (error) {
                return io_failure(file, "remove", core::system_error_message(error));
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// Puts one file in its state; returns its earlier state, or nullopt when it already was in it.
        /// </summary>
        core::result<std::optional<generated_file_state>> change_state(
          const std::filesystem::path &folder,
          const generated_file_state &state
        ) {
            if (!is_owned_name(state.name)) {
                return core::make_error(
                  core::error_code::INVALID_ARGUMENT,
                  "'{}' is not a file the UI code generator writes",
                  state.name
                );
            }
            const std::filesystem::path file = folder / std::filesystem::path(state.name);
            CONJURE_TRY_ASSIGN(std::optional<std::string> current, read_state(file));
            if (current == state.text) {
                return std::optional<generated_file_state>();
            }
            CONJURE_TRY(put_state(file, state.text));
            return std::optional<generated_file_state>(generated_file_state{state.name, std::move(current)});
        }

        // Puts each file in its state, in order, and returns the earlier state of every file it changed. All or
        // nothing: a name the generator does not own changes nothing, and when a change fails the files changed
        // before it are put back, last first; 'outUnchanged' tells whether that worked.
        core::result<std::vector<generated_file_state>> change_states(
          const std::filesystem::path &folder,
          std::span<const generated_file_state> states,
          bool *outUnchanged = nullptr
        ) {
            for (const generated_file_state &state : states) {
                if (!is_owned_name(state.name)) {
                    return core::make_error(
                      core::error_code::INVALID_ARGUMENT,
                      "'{}' is not a file the UI code generator writes",
                      state.name
                    );
                }
            }
            std::vector<generated_file_state> earlier = {};
            for (const generated_file_state &state : states) {
                core::result<std::optional<generated_file_state>> changed = change_state(folder, state);
                if (changed.has_value()) {
                    if (changed.value().has_value()) {
                        earlier.push_back(std::move(*changed.value()));
                    }
                    continue;
                }
                const core::error &failure = changed.get_error();
                for (auto undo = earlier.rbegin(); undo != earlier.rend(); ++undo) {
                    const core::result<std::optional<generated_file_state>> restored = change_state(folder, *undo);
                    if (!restored.has_value()) {
                        return core::make_error(
                          failure.generic_code(),
                          "{}; putting back the files changed before it failed too: {}",
                          failure.message(),
                          restored.get_error().message()
                        );
                    }
                }
                if (outUnchanged != nullptr) {
                    *outUnchanged = true;
                }
                return core::make_error(
                  failure.generic_code(),
                  "{}; the files changed before it were put back",
                  failure.message()
                );
            }
            return earlier;
        }
    }

    std::optional<std::string> reserved_contract_name_reason(std::string_view name) {
        const std::string lower = ascii_lower(name);
        for (const std::string_view reserved : RESERVED_CONTRACT_NAMES) {
            if (lower != ascii_lower(reserved)) {
                continue;
            }
            if (reserved == RESERVED_CONTRACT_NAMES[0]) {
                return std::format("the name '{}' is taken by the namespace of the UI library's types", name);
            }
            return std::format("the name '{}' is taken by the generated {}", name, reserved);
        }
        for (const std::string_view device : WINDOWS_DEVICE_NAMES) {
            if (lower == ascii_lower(device)) {
                return std::format("the name '{}' is a Windows device name, which cannot name the facade's file", name);
            }
        }
        // C# names are case-sensitive, so a name that differs from one of these in case hides nothing.
        for (const std::string_view space : SCRIPT_NAMESPACES) {
            if (name == space) {
                return std::format(
                  "the name '{}' is the namespace {}, which a facade of that name would hide from the project's "
                  "scripts",
                  name,
                  space
                );
            }
        }
        for (const std::string_view type : SDK_TYPE_NAMES) {
            if (name == type.substr(type.rfind('.') + 1)) {
                return std::format(
                  "the name '{}' is taken by the Conjure SDK type {}, which a facade of that name would hide from "
                  "the project's scripts",
                  name,
                  type
                );
            }
        }
        return std::nullopt;
    }

    std::string read_root_namespace(std::string_view projectFileText) {
        constexpr std::string_view OPEN = "<RootNamespace>";
        constexpr std::string_view CLOSE = "</RootNamespace>";
        const usize start = projectFileText.find(OPEN);
        if (start != std::string_view::npos) {
            const usize valueStart = start + OPEN.size();
            const usize end = projectFileText.find(CLOSE, valueStart);
            if (end != std::string_view::npos) {
                std::string name = trim(projectFileText.substr(valueStart, end - valueStart));
                if (!name.empty()) {
                    return name;
                }
            }
        }
        return std::string(DEFAULT_ROOT_NAMESPACE);
    }

    core::result<std::vector<generated_file>> generate_game_ui(
      const codegen_input &input,
      std::vector<conjure::ui::ui_diagnostic> &diagnostics,
      const assets::asset_path_resolver &resolver
    ) {
        diagnostics.clear();
        if (!is_namespace_name(input.rootNamespace)) {
            diagnostics.push_back(make_diagnostic(
              "UI_ROOT_NAMESPACE_INVALID",
              engine::GAME_PROJECT_FILE_NAME,
              "",
              std::format(
                "the RootNamespace '{}' is not a C# namespace the generated code can use",
                input.rootNamespace
              )
            ));
        }

        std::vector<const ui_document_source *> sources = {};
        for (const ui_document_source &source : input.documents) {
            sources.push_back(&source);
        }
        std::sort(sources.begin(), sources.end(), [](const ui_document_source *left, const ui_document_source *right) {
            return left->assetPath < right->assetPath;
        });

        std::vector<codegen_contract> contracts = {};
        std::vector<std::string> failedPaths = {};
        std::map<std::string, const ui_document_source *> nameOwners = {};
        const conjure::ui::ui_source_reader bases =
          [&sources, &input](std::string_view path) -> core::result<std::string> {
            const auto named = [path](const ui_document_source *source) { return source->assetPath == path; };
            const auto found = std::find_if(sources.begin(), sources.end(), named);
            if (found != sources.end()) {
                return (*found)->text;
            }
            if (input.bases) {
                return input.bases(path);
            }
            return core::make_error(conjure::ui::ui_error::DOCUMENT_INVALID, "the project has no such UI document");
        };
        // All of them first: what is wrong with a base's own members is said of the base alone.
        struct read_document {
            const ui_document_source *source = nullptr;
            std::vector<conjure::ui::ui_diagnostic> diagnostics = {};
            core::result<conjure::ui::contract> contract;
        };
        std::vector<read_document> read = {};
        for (const ui_document_source *source : sources) {
            std::vector<conjure::ui::ui_diagnostic> found = {};
            core::result<conjure::ui::contract> contract =
              conjure::ui::parse_ui_contract(source->text, source->assetPath, found, resolver, bases);
            read.push_back(read_document{source, std::move(found), std::move(contract)});
        }
        const auto base_of = [&read](const conjure::ui::contract &derived) -> const conjure::ui::contract * {
            const auto extended = [&derived](const read_document &each) {
                return each.contract.has_value() && each.contract.value().hash == derived.ancestors.front().hash;
            };
            const auto found =
              derived.ancestors.empty() ? read.end() : std::find_if(read.begin(), read.end(), extended);
            return found != read.end() ? &found->contract.value() : nullptr;
        };
        for (read_document &document : read) {
            const ui_document_source *source = document.source;
            std::vector<conjure::ui::ui_diagnostic> &documentDiagnostics = document.diagnostics;
            const core::result<conjure::ui::contract> &contract = document.contract;
            if (!contract.has_value()) {
                if (documentDiagnostics.empty()) {
                    documentDiagnostics.push_back(make_diagnostic(
                      "UI_SCHEMA",
                      source->assetPath,
                      "",
                      std::string(contract.get_error().message())
                    ));
                }
                std::move(documentDiagnostics.begin(), documentDiagnostics.end(), std::back_inserter(diagnostics));
                failedPaths.push_back(source->assetPath);
                continue;
            }
            const std::string &name = contract.value().name;
            if (const std::optional<std::string> reason = reserved_contract_name_reason(name)) {
                // ui.edit cannot rename a contract, so the remedy is an edit of the document's contract.name.
                diagnostics.push_back(make_diagnostic(
                  CONTRACT_NAME_TAKEN,
                  source->assetPath,
                  "/contract/name",
                  std::format("{}; change the document's contract.name to another name", *reason)
                ));
            } else if (const auto owner = nameOwners.find(ascii_lower(name)); owner != nameOwners.end()) {
                diagnostics.push_back(make_diagnostic(
                  CONTRACT_NAME_TAKEN,
                  source->assetPath,
                  "/contract/name",
                  std::format(
                    "the contract name '{}' is taken by {}: each document of a project needs a contract name of its "
                    "own (names that differ only in case are one name)",
                    name,
                    owner->second->assetPath
                  )
                ));
            } else {
                nameOwners.emplace(ascii_lower(name), source);
            }
            codegen_contract entry = {};
            entry.source = source;
            entry.contract = contract.value();
            check_member_names(entry, base_of(entry.contract), diagnostics);
            contracts.push_back(std::move(entry));
        }

        std::map<std::string, const codegen_contract *> byPath = {};
        for (const codegen_contract &entry : contracts) {
            byPath.emplace(entry.source->assetPath, &entry);
        }

        conjure::ui::registry_document registry = {};
        if (input.registry.has_value()) {
            std::vector<conjure::ui::ui_diagnostic> registryDiagnostics = {};
            core::result<conjure::ui::registry_document> parsed =
              conjure::ui::parse_registry_document(
                input.registry->text, registryDiagnostics, input.registry->assetPath
              );
            if (parsed.has_value()) {
                registry = std::move(parsed).value();
            } else {
                std::move(registryDiagnostics.begin(), registryDiagnostics.end(), std::back_inserter(diagnostics));
            }
            for (usize index = 0; index < registry.instances.size(); ++index) {
                const conjure::ui::registry_entry &entry = registry.instances[index];
                if (std::find(INSTANCES_MEMBER_NAMES.begin(), INSTANCES_MEMBER_NAMES.end(), entry.name) !=
                    INSTANCES_MEMBER_NAMES.end()) {
                    diagnostics.push_back(make_diagnostic(
                      "UI_MEMBER_RESERVED_NAME",
                      input.registry->assetPath,
                      std::format("/instances/{}/name", index),
                      std::format(
                        "'{}' is a member of UiInstances, so UI.Instances.{} would never reach this registration: "
                        "rename it",
                        entry.name,
                        entry.name
                      )
                    ));
                }
                const bool failed = std::find(failedPaths.begin(), failedPaths.end(), entry.asset) != failedPaths.end();
                if (!byPath.contains(entry.asset) && !failed) {
                    diagnostics.push_back(make_diagnostic(
                      "UI_ASSET_NOT_FOUND",
                      input.registry->assetPath,
                      std::format("/instances/{}/asset", index),
                      std::format(
                        "the registration '{}' names {}, which is not a UI document of the project",
                        entry.name,
                        entry.asset
                      )
                    ));
                }
            }
        }

        if (!diagnostics.empty()) {
            return diagnostics_error(diagnostics);
        }

        std::sort(contracts.begin(), contracts.end(), [](const codegen_contract &left, const codegen_contract &right) {
            return left.contract.name < right.contract.name;
        });
        byPath.clear();
        for (const codegen_contract &entry : contracts) {
            byPath.emplace(entry.source->assetPath, &entry);
        }

        std::vector<generated_file> files = {};
        for (const codegen_contract &entry : contracts) {
            files.push_back(generated_file{
              entry.contract.name + std::string(GENERATED_SOURCE_SUFFIX),
              facade_text(entry, input.rootNamespace)
            });
        }
        files.push_back(generated_file{
          std::string(INSTANCES_FILE_NAME),
          instances_text(input.registry, registry, byPath, input.rootNamespace)
        });
        files.push_back(generated_file{std::string(GLOBAL_USINGS_FILE_NAME), global_usings_text(input.rootNamespace)});
        files.push_back(generated_file{std::string(MANIFEST_FILE_NAME), manifest_text(contracts)});
        return files;
    }

    conjure::ui::ui_source_reader document_reader(const assets::asset_database &database) {
        return [&database](std::string_view path) -> core::result<std::string> {
            const std::optional<assets::asset_id> id = database.find_by_path(path);
            const std::optional<assets::asset_record> record = id.has_value() ? database.find(*id) : std::nullopt;
            const std::optional<std::string> filePath = id.has_value() ? database.file_path_of(*id) : std::nullopt;
            const std::span<const assets::asset_mount> mounts = database.mounts();
            if (!record.has_value() || !filePath.has_value() || record->mountIndex >= mounts.size()) {
                return core::make_error(core::error_code::NOT_FOUND, "the project has no such UI document");
            }
            return mounts[record->mountIndex].fileSystem->read_text_file(*filePath);
        };
    }

    core::result<codegen_input> collect_project_sources(
      const assets::asset_database &database,
      const engine::project &project,
      std::vector<conjure::ui::ui_diagnostic> &diagnostics
    ) {
        diagnostics.clear();
        codegen_input input = {};
        input.bases = document_reader(database);

        const std::span<const assets::asset_mount> mounts = database.mounts();
        for (const assets::asset_record &record : database.records()) {
            if (record.is_sub_asset() || record.mountIndex >= mounts.size()) {
                continue;
            }
            const bool document = mounts[record.mountIndex].name == ASSETS_MOUNT_NAME &&
                                  ends_with(record.relativePath, conjure::ui::UI_DOCUMENT_EXTENSION);
            if (!document) {
                continue;
            }
            const std::optional<std::string> assetPath = database.asset_path_of(record.id);
            const std::optional<std::string> filePath = database.file_path_of(record.id);
            if (!assetPath.has_value() || !filePath.has_value()) {
                continue;
            }
            CONJURE_TRY_ASSIGN(std::string text, database.vfs().read_text_file(*filePath));
            input.documents.push_back(ui_document_source{*assetPath, record.id, std::move(text)});
        }

        const std::string &registryPath = project.description().ui.registry;
        if (!registryPath.empty()) {
            const std::optional<assets::asset_id> id = database.find_by_path(registryPath);
            const std::optional<std::string> filePath = id.has_value() ? database.file_path_of(*id) : std::nullopt;
            if (!filePath.has_value()) {
                diagnostics.push_back(make_diagnostic(
                  "UI_ASSET_NOT_FOUND",
                  project.file_name(),
                  "/ui/registry",
                  std::format("ui.registry names {}, which the project does not hold", registryPath)
                ));
                return diagnostics_error(diagnostics);
            }
            CONJURE_TRY_ASSIGN(std::string text, database.vfs().read_text_file(*filePath));
            input.registry = ui_registry_source{registryPath, std::move(text)};
        }

        CONJURE_TRY_ASSIGN(
          const std::optional<std::string> projectFile,
          read_state(project.root_directory() / std::filesystem::path(engine::GAME_PROJECT_FILE_NAME))
        );
        if (projectFile.has_value()) {
            input.rootNamespace = read_root_namespace(*projectFile);
        }
        return input;
    }

    core::result<std::vector<generated_file_state>> write_generated_files(
      const std::filesystem::path &folder,
      std::span<const generated_file> files,
      bool *outUnchanged
    ) {
        // Listing and reading the prior generation cannot leave a partial write.
        if (outUnchanged != nullptr) {
            *outUnchanged = true;
        }
        std::vector<std::string> stale = {};
        const core::result<std::vector<core::vfs::native_entry>> entries = core::vfs::list_native_directory(folder);
        if (!entries.has_value() && !entries.get_error().is(core::error_code::NOT_FOUND)) {
            return io_failure(folder, "list", entries.get_error().message());
        }
        if (entries.has_value()) {
            for (const core::vfs::native_entry &entry : entries.value()) {
                const std::u8string utf8 = entry.path.filename().generic_u8string();
                std::string name(utf8.begin(), utf8.end());
                const bool named = std::any_of(files.begin(), files.end(), [&name](const generated_file &file) {
                    return file.name == name;
                });
                if (entry.kind != core::vfs::native_entry_kind::REGULAR_FILE || named ||
                    !is_owned_name(name)) {
                    continue;
                }
                // Other generators end their files the same way.
                CONJURE_TRY_ASSIGN(const std::optional<std::string> text, read_state(entry.path));
                if (text.has_value() && begins_with_own_lines(*text)) {
                    stale.push_back(std::move(name));
                }
            }
        }
        std::sort(stale.begin(), stale.end());

        // The removals go first: on a file system that ignores case, a facade renamed only in case ("Hud" from
        // "HUD") is one file, which a removal after the write would delete.
        std::vector<generated_file_state> target = {};
        for (std::string &name : stale) {
            target.push_back(generated_file_state{std::move(name), std::nullopt});
        }
        for (const generated_file &file : files) {
            target.push_back(generated_file_state{file.name, file.text});
        }
        if (outUnchanged != nullptr) {
            *outUnchanged = false;
        }
        return change_states(folder, target, outUnchanged);
    }

    core::result<std::vector<generated_file_state>> apply_generated_files(
      const std::filesystem::path &folder,
      std::span<const generated_file_state> states,
      bool *outUnchanged
    ) {
        std::vector<generated_file_state> reversed(states.rbegin(), states.rend());
        CONJURE_TRY_ASSIGN(std::vector<generated_file_state> earlier, change_states(folder, reversed, outUnchanged));
        // The states it replaced, in the order of 'states'; a file already in its state replaces itself.
        std::vector<generated_file_state> replaced(states.begin(), states.end());
        for (generated_file_state &state : earlier) {
            for (generated_file_state &slot : replaced) {
                if (slot.name == state.name) {
                    slot = std::move(state);
                    break;
                }
            }
        }
        return replaced;
    }

    core::json::document generated_states_to_json(std::span<const generated_file_state> states) {
        core::json::document json = core::json::document::array();
        for (const generated_file_state &state : states) {
            core::json::document item = core::json::document::object();
            item.set("name", std::string_view(state.name));
            if (state.text.has_value()) {
                item.set("text", std::string_view(*state.text));
            } else {
                item.set_null("text");
            }
            json.push_back(item);
        }
        return json;
    }

    core::result<std::vector<generated_file_state>> generated_states_from_json(const core::json::value &json) {
        if (!json.is_array()) {
            return core::make_error(core::error_code::INVALID_ARGUMENT, "generated file states are a JSON array");
        }
        std::vector<generated_file_state> states = {};
        for (const core::json::value item : json) {
            const core::json::value name = item["name"];
            const core::json::value text = item["text"];
            if (!item.is_object() || !name.is_string() || !(text.is_string() || text.is_null())) {
                return core::make_error(
                  core::error_code::INVALID_ARGUMENT,
                  "a generated file state is {{\"name\": string, \"text\": string or null}}"
                );
            }
            if (!is_owned_name(name.as_string())) {
                return core::make_error(
                  core::error_code::INVALID_ARGUMENT,
                  "'{}' is not a file the UI code generator writes",
                  name.as_string()
                );
            }
            generated_file_state state = {};
            state.name = std::string(name.as_string());
            if (text.is_string()) {
                state.text = std::string(text.as_string());
            }
            states.push_back(std::move(state));
        }
        return states;
    }
}
