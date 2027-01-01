#pragma once

#include "conjure/core/types.h"

#include <array>
#include <string_view>

// The texts of property_help.h, as a table of their own, so that test_property_help.cpp can hold it to the fields and
// settings that exist: one without a text fails there, and so does a text whose field or setting is gone. Each says
// what a person making a game gets from the value, as the code that reads it works: its unit, limits and default where
// they matter, and when a change applies if that is not at once. Simple words, one to three short sentences, what one
// sees before what it is called, no name of code or of the project file.

namespace conjure::editor::help {

    /// <summary>
    /// One text: the type and field, or the section and key, it is about.
    /// </summary>
    struct help_entry {
        std::string_view owner = {};
        std::string_view key = {};
        std::string_view text = {};
    };

    // Import settings and cooked facts, by the id the importer writes to the sidecar.
    inline constexpr auto IMPORT_SETTING_TEXTS = std::to_array<help_entry>({
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        {"conjure.renderer.gltf", "collision",
          "Exact keeps openings for static or kinematic objects. Simplified wraps each mesh for moving objects "
          "and fills holes and hollows. Split an arch into posts and a lintel, or use Exact for a fixed arch. "
          "With Exact, a thin sheet stops rigid bodies only from the front even if drawn on both sides, "
          "so give walls thickness.\n"
          "New models start with Exact, and Use default sets it again."},
        {"conjure.renderer.gltf", "scale", "Multiplies the size of the model. Use a number above zero."},
        {"conjure.renderer.gltf", "generateTangents", "Builds directions for normal maps from the texture layout."},
        {"conjure.renderer.gltf", "importCameras", "Adds the cameras from the model to the prefab."},
        {"conjure.renderer.gltf", "importLights", "Adds the lights from the model to the prefab."},
#endif
        {"conjure.audio.clip", "kind",
          "Whether Assets lists it as music or as a sound. It changes nothing about how it plays.\n"
          "Automatic: a streamed file is music, any other a sound."},
        {"conjure.audio.clip", "storage",
          "In memory: decoded once when it loads. Starts at once, best for short sounds, takes the most memory.\n"
          "Streamed: decoded while it plays. Best for music.\n"
          "Automatic: streamed when it is longer than Stream over."},
        {"conjure.audio.clip", "streamThresholdSeconds",
          "With Storage on Automatic, a file longer than this is streamed."},
        {"conjure.audio.clip", "forceMono",
          "Mixes all channels into one. Use it for sounds that play from a place in the scene."},
        {"conjure.audio.clip", "sampleRate", "A lower rate takes less memory and loses high tones."},
        {"conjure.audio.clip", "normalize", "Makes the file as loud as it can be without distortion."},
        {"conjure.renderer.texture", "colourSpace",
          "sRGB for pictures you see, such as colour and glow.\n"
          "Linear for data, such as normal, roughness and metal maps: they look wrong as sRGB."},
        {"conjure.renderer.texture", "filter",
          "Linear smooths the texture when it is enlarged. Point keeps hard pixels, for pixel art."},
        {"conjure.renderer.texture", "wrap",
          "What is drawn past the edge: the texture again, its last pixels, or the texture mirrored."},
        {"conjure.renderer.texture", "generateMips",
          "Smaller copies for when it is far away. Without them it shimmers. Takes a third more memory."},
        {"conjure.renderer.texture", "pixelsPerUnit",
          "Pixels per metre on a new sprite. Changing this leaves placed sprites at their current sizes."},
        {"conjure.renderer.texture", "spriteSheet",
          "Cut this picture into named frames and clips shared by all sprites using it."},
    });

    inline constexpr std::string_view STREAMED_HELP =
      "Does nothing for a streamed file. Set Storage to In memory to use it.";
    inline constexpr std::array<help_entry, 5> IMPORT_DISABLED_TEXTS = {{
        {"conjure.renderer.gltf", "collision", "This editor was built without physics support."},
        {"conjure.audio.clip", "streamThresholdSeconds", "Only used while Storage is Automatic."},
        {"conjure.audio.clip", "forceMono", STREAMED_HELP},
        {"conjure.audio.clip", "sampleRate", STREAMED_HELP},
        {"conjure.audio.clip", "normalize", STREAMED_HELP},
    }};

    inline constexpr std::array<help_entry, 2> IMPORT_FACT_TEXTS = {{
        {"conjure.audio.clip", "memory", "What it takes while it is loaded"},
        {"conjure.renderer.texture", "memory", "What it takes on the graphics card"},
    }};

    // Component fields and the fields of the structs inside them, by registered type name.
    inline constexpr std::array<help_entry, 284> FIELD_TEXTS = {{
        // Scene
        {"conjure.scene.local_transform", "position",
          "Where the entity is, in metres, measured from its parent, or from the centre of the world without one."},
        {"conjure.scene.local_transform", "rotation",
          "How the entity is turned around X, Y and Z, in degrees, compared with its parent."},
        {"conjure.scene.local_transform", "scale",
          "How large the entity is along each axis: 1 is its own size, 2 is twice that. Its children grow and shrink "
          "with it."},
        {"conjure.scene.name", "value",
          "The entity's name in the Hierarchy. Scripts can find the entity by it."},
        {"conjure.scene.tag", "value",
          "A word for what the entity is, such as Enemy. Scripts can find every entity with the same tag."},
        {"conjure.scene.layer", "index",
          "The number of the entity's group, 0 to 31, which scripts can search by. Project Settings shows each "
          "group's name on its Layers page. What a camera draws and what collides have layers of their own."},
        {"conjure.scene.guid", "value",
          "The entity's permanent id. It stays the same when the entity is renamed or moved."},
        {"conjure.scene.parent", "value",
          "The entity this one belongs to: it moves, turns and grows with it. Drag the entity in the Hierarchy to "
          "change it."},
        {"conjure.scene.parent", "siblingIndex",
          "The entity's place among its parent's children, counted from 0."},
        {"conjure.scene.prefab_instance", "prefab",
          "The prefab this entity was made from."},
        {"conjure.scene.prefab_link", "assetGuid",
          "The id of the matching entity in the prefab, used to compare the two."},
        // Audio
        {"conjure.audio.audio_source", "clip",
          "The sound to play. If you change it while the old one plays, the new one is heard the next time the sound "
          "starts."},
        {"conjure.audio.audio_source", "volume",
          "How loud the sound is, from 0 (silent) to 2 (double). 1 plays it as recorded. A sound that is playing "
          "changes at once."},
        {"conjure.audio.audio_source", "pitch",
          "How high and fast the sound plays, from 0.25 to 4. 2 is an octave higher and twice as fast, 0.5 an octave "
          "lower and half as fast."},
        {"conjure.audio.audio_source", "loop",
          "Starts the sound again each time it ends."},
        {"conjure.audio.audio_source", "spatial",
          "On, the sound comes from the entity's position and gets quieter with distance, and a stereo sound plays "
          "as mono. Off, it sounds the same everywhere, as music does."},
        {"conjure.audio.audio_source", "playOnStart",
          "Starts the sound by itself once the entity is in the running game. Off, a script has to start it."},
        {"conjure.audio.audio_source", "oneShot",
          "Removes the entity and its children when the sound ends or a script stops it, for effects that are heard "
          "once. With Loop on the sound never ends by itself."},
        {"conjure.audio.audio_source", "group",
          "The mix group the sound plays through, such as Music, whose volume then applies too. Empty, or a name the "
          "project doesn't have, uses the master volume alone."},
        {"conjure.audio.audio_source", "attenuation",
          "How the sound fades with distance. None never fades, Linear fades evenly, Inverse and Exponential fade "
          "fast near the source and slowly further away. Only for spatial sounds."},
        {"conjure.audio.audio_source", "minDistance",
          "A spatial sound plays at full volume up to this distance, in metres, and fades beyond it. At least 0.01."},
        {"conjure.audio.audio_source", "maxDistance",
          "Past this distance, in metres, a spatial sound gets no quieter. With Linear fading and a rolloff of 1 it "
          "is silent from here on. Keep it above the minimum distance, or the sound never fades."},
        {"conjure.audio.audio_source", "rolloff",
          "How strongly distance makes a spatial sound quieter, from 0 (not at all) to 10. 1 is the usual."},
        {"conjure.audio.audio_listener", "gain",
          "The volume heard through this listener, from 0 (silent) to 2 (double). You hear the first listener "
          "that is on, with its object and parents also on. Turning all listeners off silences the game."},
        // Physics
        {"conjure.physics.joint", "other",
          "Paste the partner's identifier, or clear this field to attach to the world."},
        {"conjure.physics.joint", "body",
          "Use Parent to put a second joint on the body's child."},
        {"conjure.physics.joint", "toWorld",
          "The partner is missing. Turn this on to attach to the world."},
        {"conjure.physics.joint", "collideConnected",
          "Allow these two bodies to touch while connected."},
        {"conjure.physics.joint", "kind",
          "Turn, slide, weld two bodies, or connect their anchors with a rope or rod."},
        {"conjure.physics.joint", "anchor",
          "Pivot in local metres, before scaling."},
        {"conjure.physics.joint", "axis",
          "Direction of the hinge or rail in local space. Use a nonzero vector."},
        {"conjure.physics.joint", "limits",
          "Stop at the two angles or travel distances."},
        {"conjure.physics.joint", "drive",
          "Turn or slide at a given speed, or spring back to the starting pose."},
        {"conjure.physics.joint", "spring",
          "Let a rod stretch and compress. Turn off before changing one length."},
        {"conjure.physics.joint", "minimumAngle",
          "Lower stop in degrees from the starting angle. Use zero or a negative value."},
        {"conjure.physics.joint", "maximumAngle",
          "Upper stop in degrees from the starting angle. Use zero or a positive value."},
        {"conjure.physics.joint", "minimumTravel",
          "Lower stop in metres from the starting point."},
        {"conjure.physics.joint", "maximumTravel",
          "Upper stop in metres from the starting point."},
        {"conjure.physics.joint", "angularSpeed",
          "Degrees per second about the axis. Negative reverses direction."},
        {"conjure.physics.joint", "speed",
          "Metres per second along the axis. Negative reverses direction."},
        {"conjure.physics.joint", "frequency",
          "Spring frequency in hertz."},
        {"conjure.physics.joint", "damping",
          "Damping ratio. One is critically damped."},
        {"conjure.physics.joint", "maxForce",
          "Hinge torque in N m or slider force in N. Zero means no limit."},
        {"conjure.physics.joint", "minimumLength",
          "Zero for a rope. Match the maximum for a rod or spring."},
        {"conjure.physics.joint", "maximumLength",
          "Longest distance in metres. Must be positive."},
        {"conjure.physics.joint", "otherAnchor",
          "Anchor in the other body's local metres, before scaling."},
        {"conjure.physics.joint", "worldOffset",
          "From the starting pivot in world metres. This end stays still."},
        {"conjure.physics.rigid_body", "motionType",
          "Static never moves, Kinematic is moved by scripts and pushes others aside, and Dynamic is moved by "
          "gravity, forces, and collisions. Add a collider here or on a child without its own rigid body."},
        {"conjure.physics.rigid_body", "layer",
          "The number of the physics layer, which decides what this collides with. A new project has only layer 0, "
          "and a number without a layer counts as 0. It is separate from the entity's own layer."},
        {"conjure.physics.rigid_body", "flags",
          "Continuous collision stops a fast body from passing through thin walls, and the locks stop it moving "
          "along or turning around an axis. Kinematic moves with transform lets a kinematic body push others when a "
          "script changes its position. Off, it jumps there."},
        {"conjure.physics.rigid_body", "mass",
          "The body's weight in kilograms, 1 by default. 0 works it out from the size of its colliders, 1000 "
          "kilograms for each cubic metre, as if they were made of water."},
        {"conjure.physics.rigid_body", "linearDamping",
          "How quickly the body slows down by itself, per second. 0 never slows it. The default is 0.05."},
        {"conjure.physics.rigid_body", "angularDamping",
          "How quickly the body stops turning by itself, per second. 0 never slows it. The default is 0.05."},
        {"conjure.physics.rigid_body", "gravityFactor",
          "How strongly gravity pulls the body: 1 is normal, 0 is weightless, and a negative number makes it rise."},
        {"conjure.physics.rigid_body", "maxLinearVelocity",
          "The fastest the body can move, in metres per second. The default is 500."},
        {"conjure.physics.rigid_body", "linearVelocity",
          "How fast the body is moving along X, Y and Z, in metres per second. The running game fills it in."},
        {"conjure.physics.rigid_body", "angularVelocity",
          "How fast the body is turning around X, Y and Z, in radians per second. The running game fills it in."},
        {"conjure.physics.rigid_body", "isSleeping",
          "On while the body rests and costs no time. It wakes when something moves it. The running game fills it in."},
        {"conjure.physics.box_collider", "halfExtents",
          "Half the size of the box along each axis, in metres, before the entity's scale: 0.5 makes a side 1 metre "
          "long, or 2 metres at a scale of 2."},
        {"conjure.physics.box_collider", "offset",
          "How far the shape's centre lies from the entity's position, in metres before the entity's scale."},
        {"conjure.physics.box_collider", "rotation",
          "How the shape is turned compared with the entity, in degrees."},
        {"conjure.physics.box_collider", "isTrigger",
          "Lets others pass through and tells scripts when they touch it. A dynamic trigger falls through the "
          "floor. Turn this on for all colliders together, except on a child of a solid body, where a trigger "
          "can sit beside a solid collider."},
        {"conjure.physics.sphere_collider", "radius",
          "The sphere's radius, in metres. It follows the entity's scale only when that is the same on every axis."},
        {"conjure.physics.sphere_collider", "offset",
          "How far the shape's centre lies from the entity's position, in metres before the entity's scale."},
        {"conjure.physics.sphere_collider", "isTrigger",
          "Lets others pass through and tells scripts when they touch it. A dynamic trigger falls through the "
          "floor. Turn this on for all colliders together, except on a child of a solid body, where a trigger "
          "can sit beside a solid collider."},
        {"conjure.physics.capsule_collider", "radius",
          "The radius of the capsule and its round ends, in metres. It follows the entity's scale only when that is "
          "the same on every axis."},
        {"conjure.physics.capsule_collider", "halfHeight",
          "Half the length of the straight part between the round ends, in metres. The whole capsule is twice this "
          "plus twice the radius tall. It follows the entity's scale only when that is the same on every axis."},
        {"conjure.physics.capsule_collider", "offset",
          "How far the shape's centre lies from the entity's position, in metres before the entity's scale."},
        {"conjure.physics.capsule_collider", "rotation",
          "How the shape is turned compared with the entity, in degrees."},
        {"conjure.physics.capsule_collider", "isTrigger",
          "Lets others pass through and tells scripts when they touch it. A dynamic trigger falls through the "
          "floor. Turn this on for all colliders together, except on a child of a solid body, where a trigger "
          "can sit beside a solid collider."},
        {"conjure.physics.convex_collider", "mesh",
          "The collision mesh to wrap, such as an imported OBJ file. The shape is its outer hull, so hollows are "
          "filled in. Without a mesh this collider does nothing."},
        {"conjure.physics.convex_collider", "offset",
          "How far the shape is moved from the entity's position, in metres before the entity's scale. At 0 it lies "
          "where the same model would be drawn."},
        {"conjure.physics.convex_collider", "rotation",
          "How the shape is turned compared with the entity, in degrees."},
        {"conjure.physics.convex_collider", "convexRadius",
          "The most the shape's edges are rounded, in metres. A small shape gets less. The default is 0.05."},
        {"conjure.physics.convex_collider", "isTrigger",
          "Lets others pass through and tells scripts when they touch it. A dynamic trigger falls through the "
          "floor. Turn this on for all colliders together, except on a child of a solid body, where a trigger "
          "can sit beside a solid collider."},
        {"conjure.physics.mesh_collider", "mesh",
          "The collision mesh to use as the exact shape, such as an imported OBJ file, for floors and walls. A "
          "dynamic body can't use it: take a convex collider there. Without a mesh this collider does nothing."},
        {"conjure.physics.mesh_collider", "isTrigger",
          "Lets others pass through and only tells scripts when they touch the surface: something fully inside isn't "
          "noticed. Turn this on for all colliders together, except on a child of a solid body, where a trigger "
          "can sit beside a solid collider."},
        {"conjure.physics.physics_material", "friction",
          "How much the surface grips: 0 slides like ice, 1 holds well. Two touching surfaces share a value between "
          "theirs."},
        {"conjure.physics.physics_material", "restitution",
          "How much the surface bounces: 0 not at all, 1 keeps almost all of the speed. Of two touching surfaces the "
          "bouncier one counts."},
        {"conjure.physics.character_controller", "radius",
          "Half the character's width, in metres. The entity's scale doesn't change it. The character is its own "
          "collider: a rigid body and colliders on the same entity do nothing."},
        {"conjure.physics.character_controller", "height",
          "How tall the character is from feet to head, in metres, and never less than twice its radius. The "
          "entity's position is at the feet, and its scale doesn't change the height."},
        {"conjure.physics.character_controller", "maxSlopeAngleRadians",
          "The steepest ground the character can walk on, from 0 (flat) to 90 degrees. The default is 45."},
        {"conjure.physics.character_controller", "stepHeight",
          "How high a step the character can climb, in metres. It also follows the ground down by as much. The flags "
          "switch both on and off."},
        {"conjure.physics.character_controller", "mass",
          "The character's weight in kilograms, which presses on the bodies it stands on."},
        {"conjure.physics.character_controller", "maxStrength",
          "How hard the character can push other bodies, in newtons. The default is 100."},
        {"conjure.physics.character_controller", "padding",
          "A small gap kept around the character, in metres, so it doesn't catch on walls. The default is 0.02."},
        {"conjure.physics.character_controller", "layer",
          "The number of the physics layer, which decides what this collides with. A new project has only layer 0, "
          "and a number without a layer counts as 0. It is separate from the entity's own layer."},
        {"conjure.physics.character_controller", "flags",
          "Stick to floor keeps the character on the ground when it walks downhill, Walk stairs lets it climb steps, "
          "and Apply gravity makes it fall. With Walk under objects, an object on its head that weighs no more than "
          "the character doesn't hold it in place."},
        {"conjure.physics.character_controller", "rideMovingGround",
          "Move with the ground underfoot, even on a turntable. Switch off to let the character move on its own."},
        {"conjure.physics.character_controller", "slideOnMovingGround",
          "Let the character slide when the ground starts, stops, or turns quickly. The friction of the character "
          "and the ground controls how quickly it catches up. Walking still responds straight away."},
        {"conjure.physics.character_controller", "counterSlide",
          "How much walking works against the slide, from 0 to 1. At 0 the slide carries on, and at 1 it stops as "
          "soon as the character walks. At 0.5 half of it is left after every quarter of a second of walking."},
        {"conjure.physics.character_controller", "whenLeavingAPlatform",
          "Choose how much speed to keep on a jump or a step off the edge. Keep All But Downward Speed gives a "
          "full jump even when the lift goes down."},
        {"conjure.physics.character_controller", "velocity",
          "How fast the character tries to move along X, Y and Z, in metres per second. It keeps this speed until a "
          "script sets another, and running into a wall doesn't lower the number. Gravity changes Y."},
        {"conjure.physics.character_controller", "ground",
          "Whether the character stands on the ground, on ground too steep to walk on, touches something that "
          "doesn't hold it up (Not supported), or is in the air. The running game fills it in."},
        {"conjure.physics.character_controller", "groundNormal",
          "The direction the ground under the character faces. The running game fills it in."},
        {"conjure.physics.character_controller", "groundEntity",
          "The entity the character stands on. The running game fills it in."},
        // Rendering
        {"conjure.renderer.mesh_renderer", "mesh",
          "The model to draw."},
        {"conjure.renderer.mesh_renderer", "materials",
          "The materials of the model's parts, in order. A part without one is drawn in plain grey."},
        {"conjure.renderer.mesh_renderer", "layerMask",
          "The layers this object is drawn on. Add up their values: 1 for the first layer, 2 for the second, 4 for "
          "the third, and so on. A camera draws the object when the two share a layer."},
        {"conjure.renderer.mesh_renderer", "castsShadows",
          "The object throws shadows from lights whose own Casts shadows is on. Its parts with a blended, "
          "see-through material never do."},
        {"conjure.renderer.mesh_renderer", "receivesShadows",
          "Shadows show on this object, its own as well as those of other objects."},
        {"conjure.renderer.mesh_renderer", "colour",
          "Multiplies each material's base colour on this object alone. White leaves the colours unchanged."},
        {"conjure.renderer.sprite", "texture",
          "The picture to draw."},
        {"conjure.renderer.sprite", "uvRect",
          "The part of the picture to draw: where it starts (X, Y) and how large it is (W, H), as fractions of the "
          "picture. 0, 0, 1, 1 is all of it."},
        {"conjure.renderer.sprite", "colour",
          "Tints the picture. White leaves it as it is, and a lower alpha makes it see-through."},
        {"conjure.renderer.sprite", "size",
          "The sprite's width and height, in metres in the world or in pixels on the screen."},
        {"conjure.renderer.sprite", "space",
          "World puts the sprite in the scene, where objects can hide it. Screen puts its middle at the entity's "
          "position, counted in pixels from the top left corner of the picture, with Y going down."},
        {"conjure.renderer.sprite", "layer",
          "Sprites on a higher layer are drawn in front, even of sprites nearer to the camera. From -32768 to 32767."},
        {"conjure.renderer.sprite", "order",
          "Which sprite of the same layer is in front: the higher number, even if the other sprite is nearer to the "
          "camera. From -32768 to 32767."},
        {"conjure.renderer.camera", "cameraData",
          "How the camera sees: with or without perspective, how wide, and from how near to how far."},
        {"conjure.renderer.camera", "layerMask",
          "Which models this camera draws, by their layers: add up 1 for the first layer, 2 for the second, 4 for "
          "the third, and so on. A new camera draws all of them. Sprites always show."},
        {"conjure.renderer.camera", "priority",
          "Decides which camera the game shows when there are several: the one with the highest number."},
        {"conjure.renderer.camera", "isMain",
          "While any camera has this on, the cameras without it aren't used. A new camera has it on, and between "
          "several with it on the priority decides."},
        {"conjure.renderer.camera", "postProcess",
          "Off, this camera's picture skips exposure, bloom, tone mapping, FXAA and ambient occlusion."},
        {"conjure.renderer.camera_data", "projection",
          "Perspective makes distant things smaller, as the eye sees them. Orthographic keeps every size the same, "
          "for 2D games and maps."},
        {"conjure.renderer.camera_data", "verticalFovRadians",
          "How much the camera sees from top to bottom, in degrees. A larger angle shows more and makes everything "
          "smaller. Perspective only."},
        {"conjure.renderer.camera_data", "orthographicHeight",
          "How much of the world fits into the picture from top to bottom, in metres. A smaller number zooms in. "
          "Orthographic only."},
        {"conjure.renderer.camera_data", "nearPlane",
          "The nearest distance the camera shows, in metres. Anything closer is cut off."},
        {"conjure.renderer.camera_data", "farPlane",
          "How far away the camera shows things, in metres; an object that reaches across that distance is drawn "
          "whole. An orthographic camera measures straight ahead and cuts things off there."},
        {"conjure.renderer.skylight", "sunSize",
          "The width of the sun in degrees. Turn the object or drag its arrow in Scene to move the sun."},
        {"conjure.renderer.skylight", "glow",
          "Adds a soft halo around the sun. The light on objects and the sun in reflections stay the same."},
        {"conjure.renderer.skylight", "colour",
          "Tints the daylight and the sky."},
        {"conjure.renderer.skylight", "strength",
          "How bright the sun is at noon, in lux. The light fades as the sun sets."},
        {"conjure.renderer.skylight", "shadows",
          "Lets the sun cast shadows. Only one directional light can cast them at a time."},
        {"conjure.renderer.skylight", "air",
          "More air deepens the blue of the sky and reddens the sunset. The usual amount is 1."},
        {"conjure.renderer.skylight", "haze",
          "More haze spreads a glow around the sun. The usual amount is 1."},
        {"conjure.renderer.skylight", "ozone",
          "More ozone gives twilight a deeper blue. The usual amount is 1."},
        {"conjure.renderer.skylight", "groundColour",
          "Tints the sky below the horizon and the light it casts on objects."},
        {"conjure.renderer.skylight", "horizonOffset",
          "Raises the horizon by this many degrees. A higher horizon makes the sun set sooner."},
        {"conjure.renderer.skylight", "planetRadius",
          "The radius in kilometres. On larger planets, light passes through more air near the horizon."},
        {"conjure.renderer.skylight", "nightColour",
          "The colour of the sky and its light after twilight."},
        {"conjure.renderer.skylight", "nightStrength",
          "How much light the night sky gives off. Set it to 0 for a black sky at night."},
        {"conjure.renderer.skylight", "dayClock",
          "Turns this object around its own X axis during Play. Pause stops the clock."},
        {"conjure.renderer.skylight", "dayLength",
          "Minutes of game time for one complete day and night."},
        {"conjure.renderer.light", "lightData",
          "What kind of light this is and how it shines."},
        {"conjure.renderer.light_data", "type",
          "Directional shines the same way everywhere, like the sun. Point shines in all directions, and Spot in a "
          "cone."},
        {"conjure.renderer.light_data", "position",
          "Not used here: the light shines from the entity's position, so move the entity."},
        {"conjure.renderer.light_data", "direction",
          "The way the light shines before the entity's rotation turns it. The default is straight down. Point "
          "lights shine in all directions."},
        {"conjure.renderer.light_data", "colour",
          "The colour of the light."},
        {"conjure.renderer.light_data", "intensity",
          "How bright the light is, in lux for a directional light and in candela for the others."},
        {"conjure.renderer.light_data", "range",
          "How far the light reaches, in metres. It fades to nothing by then. Point and spot lights only."},
        {"conjure.renderer.light_data", "innerRange",
          "How far a point light keeps its brightness, in metres. The light uses at most its Range."},
        {"conjure.renderer.light_data", "attenuation",
          "How a point light fades beyond its Inner Range. Natural follows the inverse square of distance. "
          "Smooth uses the Falloff you choose."},
        {"conjure.renderer.light_data", "falloff",
          "How quickly a point light fades with Smooth attenuation. Higher values fade faster."},
        {"conjure.renderer.light_data", "innerConeRadians",
          "How far from its middle a spot light keeps its full brightness, in degrees. At most the outer cone."},
        {"conjure.renderer.light_data", "outerConeRadians",
          "Where a spot light ends, in degrees from its middle, up to 90."},
        {"conjure.renderer.light_data", "sourceRadius",
          "How large the light itself is, in metres, or as an angle in radians for a directional light. Larger gives "
          "softer shadows, up to a limit. Only for the PCSS shadow filter."},
        {"conjure.renderer.light_data", "castsShadows",
          "Objects in this light throw shadows. Of several directional lights only the first with this on does."},
        {"conjure.renderer.light_data", "filter",
          "How soft this light's shadow edges are. Hard is sharp, PCF evenly soft, PCSS softer further from the "
          "object, and Default uses the filter of the shadow settings."},
        {"conjure.renderer.light_data", "shadowResolution",
          "How sharp this light's shadows are: 256, 512 or 1024 pixels. Any other number uses the nearest of them. "
          "Point and spot lights only."},
        {"conjure.renderer.environment", "environment",
          "The surroundings to show as the sky, which also light the scene from all sides. Only the first "
          "environment in the scene is used."},
        {"conjure.renderer.environment", "intensity",
          "How bright the sky and its light are. 1 leaves them as they are."},
        {"conjure.renderer.environment", "rotationRadians",
          "Turns the sky around the vertical axis, in degrees."},
        {"conjure.renderer.render_settings", "priority",
          "With several of these in the scene, the one with the highest number wins, for each group of settings on "
          "its own."},
        {"conjure.renderer.render_settings", "overridePostProcess",
          "The scene uses all the post-process settings below instead of the project's. A camera that has its own "
          "keeps them."},
        {"conjure.renderer.render_settings", "overrideShadows",
          "The scene uses all the shadow settings below instead of the project's."},
        {"conjure.renderer.render_settings", "overrideSsao",
          "The scene uses all the ambient occlusion settings below instead of the project's. A camera that has its "
          "own keeps them."},
        {"conjure.renderer.render_settings", "overrideAntiAliasing",
          "The scene uses all the anti-aliasing settings below instead of the project's. A script that sets "
          "anti-aliasing still wins."},
        {"conjure.renderer.render_settings", "postProcess",
          "The scene's exposure, bloom and tone mapping. Used only while the matching override above is on."},
        {"conjure.renderer.render_settings", "shadows",
          "The scene's shadows. Used only while the matching override above is on."},
        {"conjure.renderer.render_settings", "ssao",
          "The scene's ambient occlusion, the darkening of corners. Used only while the matching override above is "
          "on."},
        {"conjure.renderer.render_settings", "antiAliasing",
          "How the scene's edges are smoothed. Used only while the matching override above is on."},
        {"conjure.renderer.post_process", "overridePostProcess",
          "This entity's camera uses all the post-process settings below instead of the scene's. The camera's own "
          "Post process has to be on."},
        {"conjure.renderer.post_process", "overrideSsao",
          "This entity's camera uses all the ambient occlusion settings below instead of the scene's. The camera's "
          "own Post process has to be on."},
        {"conjure.renderer.post_process", "priority",
          "Higher numbers apply later. This camera wins a tie with a volume. This does not choose the game camera."},
        {"conjure.renderer.post_process", "postProcess",
          "This camera's exposure, bloom and tone mapping. Used only while the matching override above is on."},
        {"conjure.renderer.post_process", "ssao",
          "This camera's ambient occlusion, the darkening of corners. Used only while the matching override above is "
          "on."},
        // Post Process Volume
        {"conjure.renderer.post_process_volume", "shape",
          "The camera gets the full effect inside this box or sphere. Its centre follows this entity."},
        {"conjure.renderer.post_process_volume", "size",
          "Full width, height, and depth in local metres, before scaling. A zero side removes the effect."},
        {"conjure.renderer.post_process_volume", "radius",
          "Radius in local metres. The largest axis scale sets the size of the sphere."},
        {"conjure.renderer.post_process_volume", "offset",
          "Moves the volume away from the object's position."},
        {"conjure.renderer.post_process_volume", "priority",
          "Higher priorities blend last. A camera wins a tie for the settings it overrides."},
        {"conjure.renderer.post_process_volume", "fadeDistance",
          "How far the effect fades outside the shape in world metres. Zero gives a hard edge."},
        {"conjure.renderer.post_process_volume", "overrideManualEv100",
          "Blend manual exposure towards this volume's value as the camera enters."},
        {"conjure.renderer.post_process_volume", "manualEv100",
          "Use this brightness in manual exposure mode. A higher EV darkens the picture."},
        {"conjure.renderer.post_process_volume", "overrideExposureCompensation",
          "Blend exposure compensation towards this volume's value as the camera enters."},
        {"conjure.renderer.post_process_volume", "exposureCompensation",
          "Make the picture brighter or darker in either exposure mode. Each extra EV doubles the light."},
        {"conjure.renderer.post_process_volume", "overrideAdaptationSpeedUp",
          "Blend adaptation to brighter scenes towards this volume's value as the camera enters."},
        {"conjure.renderer.post_process_volume", "adaptationSpeedUp",
          "How quickly automatic exposure adapts to a brighter scene. Zero stops this adjustment."},
        {"conjure.renderer.post_process_volume", "overrideAdaptationSpeedDown",
          "Blend adaptation to darker scenes towards this volume's value as the camera enters."},
        {"conjure.renderer.post_process_volume", "adaptationSpeedDown",
          "How quickly automatic exposure adapts to a darker scene. Zero stops this adjustment."},
        {"conjure.renderer.post_process_volume", "overrideMinEv100",
          "Blend the lower automatic exposure limit towards this volume's value as the camera enters."},
        {"conjure.renderer.post_process_volume", "minEv100",
          "The lowest EV automatic exposure can reach. Raise it to limit brightening."},
        {"conjure.renderer.post_process_volume", "overrideMaxEv100",
          "Blend the upper automatic exposure limit towards this volume's value as the camera enters."},
        {"conjure.renderer.post_process_volume", "maxEv100",
          "The highest EV automatic exposure can reach. Lower it to limit darkening."},
        {"conjure.renderer.post_process_volume", "overrideBloomIntensity",
          "Blend bloom intensity towards this volume's value as the camera enters."},
        {"conjure.renderer.post_process_volume", "bloomIntensity",
          "Strength of the glow around bright details when bloom is on. Zero removes the glow."},
        {"conjure.renderer.post_process_volume", "overrideReinhardWhitePoint",
          "Blend the Reinhard white point towards this volume's value as the camera enters."},
        {"conjure.renderer.post_process_volume", "reinhardWhitePoint",
          "The brightness that maps to white with the extended Reinhard curve."},
        {"conjure.renderer.post_process_volume", "overrideSsaoRadius",
          "Blend the ambient occlusion radius towards this volume's value as the camera enters."},
        {"conjure.renderer.post_process_volume", "ssaoRadius",
          "How far, in metres, nearby surfaces darken corners when ambient occlusion is on."},
        {"conjure.renderer.post_process_volume", "overrideSsaoIntensity",
          "Blend ambient occlusion strength towards this volume's value as the camera enters."},
        {"conjure.renderer.post_process_volume", "ssaoIntensity",
          "Strength of the darkening in corners when ambient occlusion is on."},
        {"conjure.renderer.post_process_volume", "overrideSsaoThickness",
          "Blend ambient occlusion thickness towards this volume's value as the camera enters."},
        {"conjure.renderer.post_process_volume", "ssaoThickness",
          "How thick surfaces appear to ambient occlusion. Reduce it to limit dark halos."},
        {"conjure.renderer.post_process_volume", "overrideExposure",
          "Exposure modes switch at half weight. Keep the mode fixed and fade Exposure "
          "Compensation for a smooth change."},
        {"conjure.renderer.post_process_volume", "exposure",
          "Exposure modes switch at half weight. Keep the mode fixed and fade Exposure "
          "Compensation for a smooth change."},
        {"conjure.renderer.post_process_volume", "overrideTonemap",
          "Tone mapping curves switch at half weight. Keep the curve fixed and fade "
          "Exposure Compensation instead."},
        {"conjure.renderer.post_process_volume", "tonemap",
          "Tone mapping curves switch at half weight. Keep the curve fixed and fade "
          "Exposure Compensation instead."},
        {"conjure.renderer.post_process_volume", "overrideAgxLook",
          "AgX looks switch at half weight. Keep the look fixed and fade Exposure "
          "Compensation for a smooth change."},
        {"conjure.renderer.post_process_volume", "agxLook",
          "AgX looks switch at half weight. Keep the look fixed and fade Exposure "
          "Compensation for a smooth change."},
        {"conjure.renderer.post_process_volume", "overrideBloomEnabled",
          "Bloom switches at half weight. For a smooth fade, leave it on and blend "
          "Bloom Intensity to zero."},
        {"conjure.renderer.post_process_volume", "bloomEnabled",
          "Bloom switches at half weight. For a smooth fade, leave it on and blend "
          "Bloom Intensity to zero."},
        {"conjure.renderer.post_process_volume", "overrideSsaoEnabled",
          "Ambient occlusion switches at half weight. For a smooth fade, leave it on "
          "and blend SSAO Intensity to zero."},
        {"conjure.renderer.post_process_volume", "ssaoEnabled",
          "Ambient occlusion switches at half weight. For a smooth fade, leave it on "
          "and blend SSAO Intensity to zero."},
        // Render settings
        {"conjure.renderer.post_process_settings", "manualEv100",
          "Each step up halves the brightness of the picture. It is an exposure value (EV100) from -16 to 24. Only "
          "for manual exposure."},
        {"conjure.renderer.post_process_settings", "exposureCompensation",
          "Makes the picture brighter (above 0) or darker (below 0), from -10 to 10. Each step up (1 EV) doubles the "
          "brightness."},
        {"conjure.renderer.post_process_settings", "adaptationSpeedUp",
          "How fast automatic exposure adjusts when the scene gets brighter, from 0 (never) to 100."},
        {"conjure.renderer.post_process_settings", "adaptationSpeedDown",
          "How fast automatic exposure adjusts when the scene gets darker, from 0 (never) to 100."},
        {"conjure.renderer.post_process_settings", "minEv100",
          "How much automatic exposure may brighten a dark scene: a lower number brightens it more. It is the lowest "
          "exposure value (EV100) used, from -16 to 24."},
        {"conjure.renderer.post_process_settings", "maxEv100",
          "How much automatic exposure may darken a bright scene: a higher number darkens it more. It is the highest "
          "exposure value (EV100) used, from -16 to 24, and not below the lowest."},
        {"conjure.renderer.post_process_settings", "bloomIntensity",
          "How strong the glow around bright areas is, from 0 to 1. The default is 0.04, and small steps already "
          "show."},
        {"conjure.renderer.post_process_settings", "reinhardWhitePoint",
          "A higher number keeps more detail in very bright areas. It is the brightness that becomes pure white, "
          "from 1 to 100. Only for the Reinhard extended tone mapping."},
        {"conjure.renderer.post_process_settings", "exposure",
          "Automatic adjusts the brightness to what the camera sees, as the eye does. With only sprites or sky in "
          "the picture it keeps a fixed brightness. Manual keeps the brightness you set."},
        {"conjure.renderer.post_process_settings", "tonemap",
          "Changes the contrast and the look of bright areas. Tone mapping fits colours brighter than a screen can "
          "show to what it can."},
        {"conjure.renderer.post_process_settings", "agxLook",
          "The colour style of AgX tone mapping: Default is neutral, Golden warm and Punchy strong in colour and "
          "contrast. The other kinds of tone mapping ignore it."},
        {"conjure.renderer.post_process_settings", "bloomEnabled",
          "Adds a glow around bright areas. It needs a model in the picture or an environment in the scene: sprites "
          "alone get no glow."},
        {"conjure.renderer.shadow_settings", "distance",
          "How far from the camera the shadows of a directional light reach, in metres, from 1 to 10000. A shorter "
          "distance makes them sharper."},
        {"conjure.renderer.shadow_settings", "splitLambda",
          "Where a directional light's shadows are sharpest: 0 spreads the detail evenly over the distance, 1 puts "
          "most of it near the camera. It places the borders between the cascades."},
        {"conjure.renderer.shadow_settings", "casterPadding",
          "How far from what the camera sees, towards a directional light, objects still throw shadows into the "
          "picture. In metres, from 0 to 1000. Raise it when shadows of tall objects go missing."},
        {"conjure.renderer.shadow_settings", "pcfRadiusTexels",
          "How soft the edges of shadows are, from 0 to 8 pixels of the shadow. Only for the PCF filter, which blurs "
          "every edge the same."},
        {"conjure.renderer.shadow_settings", "normalOffsetTexels",
          "Raise it when lit surfaces show dark stripes, lower it when shadows come loose from their objects. In "
          "pixels of the shadow, from 0 to 8."},
        {"conjure.renderer.shadow_settings", "cascadeCount",
          "More keeps a directional light's shadows sharp further from the camera, and costs more. It is the number "
          "of parts, called cascades, the shadow distance is split into, from 1 to 4."},
        {"conjure.renderer.shadow_settings", "defaultFilter",
          "How soft shadow edges are for lights whose own filter is Default. Hard is sharp, PCF evenly soft, PCSS "
          "softer further from the object. Default here is the same as PCF."},
        {"conjure.renderer.shadow_settings", "enabled",
          "Lets lights throw shadows. Each light also needs its own Casts shadows on, which is off for a new light."},
        {"conjure.renderer.ssao_settings", "radius",
          "How far the darkening of corners reaches, in metres, from 0.05 to 10."},
        {"conjure.renderer.ssao_settings", "intensity",
          "How dark corners get, from 0 (not at all) to 8. 1 is the usual."},
        {"conjure.renderer.ssao_settings", "thickness",
          "How strongly things near the end of the radius still darken a corner, from 0 (hardly) to 1 (about half). "
          "A higher number makes corners darker."},
        {"conjure.renderer.ssao_settings", "enabled",
          "Darkens corners and places where objects meet. It dims only the light from the surroundings, so it hardly "
          "shows where a light shines directly."},
        {"conjure.renderer.anti_aliasing_settings", "msaaSampleCount",
          "Smooths the edges of objects: 1 is off, and 2, 4 and 8 look smoother and cost more. Any other number, or "
          "one the graphics card doesn't have, uses the next of these below it."},
        {"conjure.renderer.anti_aliasing_settings", "post",
          "FXAA smooths every edge in the finished picture. It costs little and softens the picture slightly."},
        {"conjure.renderer.anti_aliasing_settings", "fxaaSubpixel",
          "How much FXAA softens the picture, from 0 (sharpest) to 1 (softest)."},
        {"conjure.physics.box_collider", "oneWay",
          "Choose the local side that stops bodies and characters. They can pass through the other side. "
          "Triggers still detect from both sides."},
        {"conjure.physics.sphere_collider", "oneWay",
          "Choose the local side that stops bodies and characters. They can pass through the other side. "
          "Triggers still detect from both sides."},
        {"conjure.physics.capsule_collider", "oneWay",
          "Choose the local side that stops bodies and characters. They can pass through the other side. "
          "Triggers still detect from both sides."},
        {"conjure.physics.convex_collider", "oneWay",
          "Choose the local side that stops bodies and characters. They can pass through the other side. "
          "Triggers still detect from both sides."},
        {"conjure.physics.mesh_collider", "oneWay",
          "Choose the local side that stops bodies and characters. Triggers detect both sides. Dropping through "
          "a shelf leaves lower shelves solid, even on this mesh."},
        {"conjure.renderer.sprite_animation", "frame",
          "The still frame on this sprite sheet. Leave it empty for the first frame."},
        {"conjure.renderer.sprite_animation", "clip",
          "The clip to play instead of the still frame. Leave it empty to show the still frame."},
        {"conjure.renderer.sprite_animation", "speed",
          "A multiplier for the clip's frames per second, from 0 (paused) to 16."},
        {"conjure.renderer.sprite_animation", "loop",
          "Start again after the last frame. Turn off to hold the last frame."},
        {"conjure.renderer.line", "material",
          "Uses the material's base colour and texture. Leave it empty for plain colour."},
        {"conjure.renderer.line", "startColour",
          "Tint at the first point. Lower the alpha to make this end more transparent."},
        {"conjure.renderer.line", "endColour",
          "Tint at the last point. The colour changes gradually along the line."},
        {"conjure.renderer.line", "startWidth",
          "Width at the first point, in metres."},
        {"conjure.renderer.line", "endWidth",
          "Width at the last point, in metres. Set it to zero to taper the line to a point."},
        {"conjure.renderer.line", "layer",
          "Drawing layer. Higher layers draw later, alongside sprites."},
        {"conjure.renderer.line", "order",
          "Drawing order within the layer. Higher numbers draw later."},
        {"conjure.renderer.line", "flat",
          "Keeps the width in the world XY plane. Turn off to face the camera."},
        {"conjure.renderer.line", "roundStart",
          "Rounds the first end of an open line."},
        {"conjure.renderer.line", "roundEnd",
          "Rounds the last end of an open line."},
        {"conjure.renderer.line", "closed",
          "Joins the last point to the first. Use at least three points to make a loop."},
        {"conjure.renderer.line", "pointCount",
          "How many of the 64 saved points to use, starting from the first. A line needs at least two."},
        {"conjure.renderer.line", "points",
          "Positions in metres relative to the object. The line joins them in order."},
        {"conjure.renderer.trail", "material",
          "Uses the material's base colour and texture. Leave it empty for plain colour."},
        {"conjure.renderer.trail", "startColour",
          "Tint of the fresh trail at the moving object."},
        {"conjure.renderer.trail", "endColour",
          "Tint each point approaches as it ages. Set the alpha to zero to fade the trail out."},
        {"conjure.renderer.trail", "startWidth",
          "Width at the moving object, in metres."},
        {"conjure.renderer.trail", "endWidth",
          "Width in metres that each point approaches as it ages. Zero gives the trail a pointed tail."},
        {"conjure.renderer.trail", "layer",
          "Drawing layer. Higher layers draw later, alongside sprites."},
        {"conjure.renderer.trail", "order",
          "Drawing order within the layer. Higher numbers draw later."},
        {"conjure.renderer.trail", "flat",
          "Keeps the width in the world XY plane. Turn off to face the camera."},
        {"conjure.renderer.trail", "roundStart",
          "Rounds the newest end of each stretch of trail."},
        {"conjure.renderer.trail", "roundEnd",
          "Rounds the oldest end of each stretch of trail."},
        {"conjure.renderer.trail", "emitting",
          "Leaves new points as the object moves. Turn off to let the existing trail die away."},
        {"conjure.renderer.trail", "lifetime",
          "Seconds of game time a point lasts. Zero clears the trail."},
        {"conjure.renderer.trail", "minDistance",
          "How far the object must move in metres to leave another point. Smaller steps follow bends more closely."},
        {"conjure.renderer.particle_emitter", "texture",
          "Draws this whole image on each particle. Leave it empty for a white square."},
        {"conjure.renderer.particle_emitter", "startColour",
          "Tints the image at birth. Lower the alpha to start transparent."},
        {"conjure.renderer.particle_emitter", "endColour",
          "The tint particles fade towards. Zero alpha fades them out."},
        {"conjure.renderer.particle_emitter", "gravity",
          "Accelerates living particles along world axes in metres per second squared."},
        {"conjure.renderer.particle_emitter", "rate",
          "Particles per second, in addition to bursts. Zero leaves only bursts and script calls. "
          "For an even trail, move the object with physics or in a script's fixed update."},
        {"conjure.renderer.particle_emitter", "burstCount",
          "Particles to emit at the start and on each repeat. Zero turns scheduled bursts off."},
        {"conjure.renderer.particle_emitter", "burstInterval",
          "Seconds between bursts. Zero fires only at the start."},
        {"conjure.renderer.particle_emitter", "lifetime",
          "How many seconds a new particle lives, before variation."},
        {"conjure.renderer.particle_emitter", "lifetimeVariation",
          "Randomises each lifetime. At 0.25 it can be up to 25% shorter or longer."},
        {"conjure.renderer.particle_emitter", "speed",
          "Initial speed in metres per second, before variation."},
        {"conjure.renderer.particle_emitter", "speedVariation",
          "Randomises each speed. At 0.25 it can be up to 25% slower or faster."},
        {"conjure.renderer.particle_emitter", "spreadRadians",
          "Angle from local up to the edge of the spray. Use 180 degrees to emit in all directions."},
        {"conjure.renderer.particle_emitter", "startSize",
          "Width and height in metres at birth."},
        {"conjure.renderer.particle_emitter", "endSize",
          "Width and height in metres at the end of life. Zero shrinks particles to a point."},
        {"conjure.renderer.particle_emitter", "seed",
          "Repeat the same spray with the same seed. Changing it restarts this emitter."},
        {"conjure.renderer.particle_emitter", "maxParticles",
          "Maximum live particles here. New ones drop when this or the shared limit of 16,384 fills."},
        {"conjure.renderer.particle_emitter", "additive",
          "Add light where particles overlap. Turn off for ordinary alpha blending."},
    }};

    // Project settings, by section ("" for the project's own members) and key ("" for every entry of a list).
    inline constexpr std::array<help_entry, 82> SETTING_TEXTS = {{
        // project
        {"", "folder",
          "Where the project is on this PC."},
        {"", "schema_version",
          "The version of the project file's layout. Conjure takes care of it."},
        {"", "name",
          "The name of your project, as the editor shows it."},
        {"", "version",
          "The version of your game, written as you like."},
        {"", "engine_version",
          "The version of Conjure the project was first saved with."},
        {"", "assets_root",
          "The folder with your assets."},
        {"", "cooked_root",
          "The folder with the assets in the form an exported game loads."},
        {"", "startup_scene",
          "The scene an exported game starts with, as a path in the assets folder. The editor opens it too, the next "
          "time the project opens. A game whose scene can't be found doesn't start."},
        {"", "icon",
          "The picture people see for the project, from its assets. Without one it is Conjure's own."},
        {"", "cooked",
          "Whether this is an exported game, which loads only prepared assets."},
        // modules
        {"modules", "search_paths",
          "More folders in the project to look for code modules in. Applies when the project opens next."},
        {"modules", "engine_plugins",
          "Also looks for modules in the plugins folder beside Conjure. Applies when the project opens next."},
        {"modules", "required",
          "The modules the project can't do without: it doesn't start when one is missing."},
        // window
        {"window", "title",
          "The text in the game's title bar. Clear it to use the project name again. The editor uses it too "
          "when you next open the project."},
        {"window", "width",
          "How wide the game's window is when it opens, in pixels on a screen at 100 % scale. The editor's window "
          "uses it too, the next time the project opens."},
        {"window", "height",
          "How tall the game's window is when it opens, in pixels on a screen at 100 % scale. The editor's window "
          "uses it too, the next time the project opens."},
        {"window", "fullscreen",
          "The game fills the whole screen. The editor's window uses it too, the next time the project opens."},
        {"window", "resizable",
          "Players can change the size of the game's window. The editor's window uses it too, the next time the "
          "project opens."},
        {"window", "vsync",
          "Waits for the screen before each new picture, which prevents tearing and limits the frame rate to the "
          "screen's. The editor's window uses it too, the next time the project opens."},
        {"window", "aspect_ratio",
          "The shape of the game's picture. Black bars fill the rest of a window of another shape. The Game panel "
          "shows it at once."},
        // time
        {"time", "fixed_hz",
          "How many times a second physics and fixed updates run, 60 by default. More is steadier and costs more; "
          "below 10, raise Max frame delta seconds first. Applies when the project opens next."},
        {"time", "max_frame_delta_seconds",
          "The longest time a single frame may count for, 0.1 by default, so a hitch doesn't make the game jump. It "
          "can't be shorter than one fixed step (1 divided by Fixed Hz). Applies when the project opens next."},
        {"time", "max_fixed_steps_per_frame",
          "How many fixed steps a slow frame may catch up, 8 by default. The time beyond is dropped, so the game "
          "runs slower instead of freezing. Applies when the project opens next."},
        {"time", "time_scale",
          "How fast the game runs: 1 is normal, 0.5 half as fast and 0 stands still. Applies when the project opens "
          "next."},
        {"time", "forced_frame_delta_seconds",
          "Makes every frame count for exactly this long, for recordings and tests. 0 uses the real time, and it "
          "can't be longer than Max frame delta seconds. Applies when the project opens next."},
        {"time", "interpolate_physics",
          "Smooths the movement of physics bodies between two physics steps. Applies when the project opens next."},
        // physics
        {"physics", "enabled",
          "Turns physics on for the project. Applies when the project opens next."},
        {"physics", "gravity",
          "The pull on every body along X, Y and Z, in metres per second squared, up to 1000. The default is -9.81 "
          "on Y. Applies when the project opens next."},
        {"physics", "max_bodies",
          "The most physics bodies the game can have at once, up to 8388608. The default is 65536. Applies when the "
          "project opens next."},
        {"physics", "num_body_mutexes",
          "How finely work on bodies is shared between processor cores. 0 lets the engine choose. Applies when the "
          "project opens next."},
        {"physics", "max_body_pairs",
          "The most pairs of nearby bodies physics keeps track of, from 4 to 16777216. Change it only when a warning "
          "in the Console asks for it. Applies when the project opens next."},
        {"physics", "max_contact_constraints",
          "The most contacts between bodies physics solves in one step, from 4 to 16777216. Change it only when a "
          "warning in the Console asks for it. Applies when the project opens next."},
        {"physics", "collision_steps",
          "How many smaller steps each physics step is split into, from 1 to 53. More is more exact and costs more. "
          "Applies when the project opens next."},
        {"physics", "temp_allocator_bytes",
          "The memory set aside for one physics step, in bytes, at least 1048576. A step that needs more gets "
          "slower. Applies when the project opens next."},
        {"physics", "max_jobs",
          "How many pieces of physics work can wait at once, from 64 to 2048. Change it only when a warning in the "
          "Console asks for it. Applies when the project opens next."},
        {"physics", "max_barriers",
          "A limit inside the physics engine: how many groups of its work it can wait for at once, at least 1. The "
          "default of 8 is enough. Applies when the project opens next."},
        {"physics", "max_contact_events_per_step",
          "The most contact events scripts get from one physics step. With more, some arrive a step later and those "
          "of lasting contacts are left out. Applies when the project opens next."},
        {"physics", "max_queued_commands",
          "The most changes, such as pushes, scripts can make to physics in one step, 8192 by default. Any more are "
          "refused, with a warning. Applies when the project opens next."},
        {"physics", "max_characters",
          "The most characters the game can have at once, at least 1. The default is 256. Applies when the project "
          "opens next."},
        {"physics", "deterministic",
          "The same start and the same input give the same result every time. Off is slightly faster. Applies when "
          "the project opens next."},
        {"physics", "allow_sleeping",
          "Lets bodies that rest stop costing time until something moves them. Applies when the project opens next."},
        {"physics", "time_before_sleep_seconds",
          "How long a body has to rest before it sleeps, in seconds. The default is 0.5. Applies when the project "
          "opens next."},
        {"physics", "point_velocity_sleep_threshold",
          "A body slower than this counts as resting, in metres per second. The default is 0.03. Applies when the "
          "project opens next."},
        {"physics", "num_velocity_steps",
          "How carefully speeds are worked out where bodies touch, at least 1 and 10 by default. More is steadier "
          "and costs more. Applies when the project opens next."},
        {"physics", "num_position_steps",
          "How carefully bodies that sink into each other are pushed apart, at least 1 and 2 by default. More costs "
          "more. Applies when the project opens next."},
        {"physics", "speculative_contact_distance",
          "How close two bodies come before physics treats them as touching, in metres. The default is 0.02. Applies "
          "when the project opens next."},
        {"physics", "penetration_slop",
          "How far bodies may sink into each other before they are pushed apart, in metres. The default is 0.005. "
          "Applies when the project opens next."},
        {"physics", "estimate_contact_impulses",
          "Tells scripts how hard two bodies hit when they start to touch. Off saves a little time. Applies when the "
          "project opens next."},
        // rendering
        {"rendering", "enabled",
          "Turns drawing on for an exported game. Off, it shows no picture. Applies to the next export."},
        {"rendering", "backend",
          "How the game and the editor talk to the graphics card. Auto picks what suits the PC; D3D12 or Vulkan runs "
          "only on a PC that has it. Applies when the project opens next."},
        {"rendering", "gpu_validation",
          "Checks the drawing for mistakes and reports them in the Console; exported games never do. Debug layer is "
          "slower than Off, and GPU based much slower. Applies when the project opens next."},
        {"rendering", "defaults",
          "How every scene looks unless it has settings of its own. Changes show at once."},
        // rendering.defaults
        {"rendering.defaults", "post_process",
          "Exposure, bloom and tone mapping of every scene without its own."},
        {"rendering.defaults", "shadows",
          "Shadows of every scene without its own settings."},
        {"rendering.defaults", "ssao",
          "The darkening of corners in every scene without its own settings."},
        {"rendering.defaults", "anti_aliasing",
          "How edges are smoothed in every scene without its own settings."},
        // audio
        {"audio", "enabled",
          "Turns sound on for the project. Applies when the project opens next."},
        {"audio", "backend",
          "What plays the sound. Auto and miniaudio both use the PC's sound device, and the null device plays "
          "nothing. Applies when the project opens next."},
        {"audio", "sample_rate",
          "How finely sound is mixed, from 8000 to 192000 times a second. 48000 suits almost every device. Applies "
          "when the project opens next."},
        {"audio", "device",
          "The name of the sound device to use. Empty, or a name this PC doesn't have, uses the PC's own choice. "
          "Applies when the project opens next."},
        {"audio", "master_gain",
          "The volume of the whole game, from 0 (silent) to 2 (double). Applies when the project opens next."},
        {"audio", "doppler_factor",
          "How much movement changes a sound's pitch, from 0 (not at all) to 10. Applies when the project opens "
          "next."},
        {"audio", "speed_of_sound",
          "How fast sound travels, in metres per second, always above 0. Only the Doppler effect uses it. "
          "Applies when the project opens next."},
        {"audio", "groups",
          "The mix groups sounds can play through, each with its volume and the group it belongs to. Changes apply "
          "the next time you press Play."},
        // assets
        {"assets", "hot_reload",
          "Import changed files while the project is open. Script compilation has its own Hot reload setting. "
          "Applies when the project opens next."},
        {"assets", "always_include",
          "Assets the next export contains even if only a script loads them. Use Add Files, drop an asset, or type "
          "its path. Right-click a row to move or remove it."},
        // scripting
        {"scripting", "enabled",
          "Turns C# scripts on for the project. Applies when the project opens next."},
        {"scripting", "required",
          "An exported game doesn't start when its scripts can't be loaded. Off, it starts without them. Applies to "
          "the next export."},
        {"scripting", "assembly",
          "The built scripts the game loads, as a path in the project folder. An export points it at its own copy. "
          "The editor doesn't use it: it loads its own build of the scripts in your assets."},
        {"scripting", "hot_reload",
          "Compile saved scripts automatically while you edit. Automatic compilation waits until you stop playing. "
          "With this off, choose Compile scripts or Play."},
        {"scripting", "export_mode",
          "Framework-dependent makes a smaller game, whose players need .NET on their PC. Self-contained puts .NET "
          "into the game, but the downloaded editor can't export it. Applies to the next export."},
        {"scripting", "debug_symbols",
          "Adds the files that name the line of a script error to the exported game. Applies to the next export."},
        // ui
        {"ui", "registry",
          "The file that lists the screens of your game's interface. Empty, the game has none. Applies the next time "
          "you press Play."},
        {"ui", "default_font",
          "The font of interface text that names none of its own. Empty, such text shows as boxes and stops an "
          "export. Applies the next time you press Play."},
        {"ui", "engine_font_fallback",
          "Characters that a text's own fonts lack are drawn with Inter, the engine's font, instead of as boxes. An "
          "export that contains another font then contains Inter too. Applies the next time you press Play."},
        {"ui", "scale_policy",
          "Fit the whole interface, match its height, or use the screen's scale. For sharp raster fonts, bake the "
          "sizes you need at the new scale. Applies the next time you press Play."},
        {"ui", "reference_size",
          "The width and height at which one interface unit equals one pixel, ignored with Screen's Scale. Bake "
          "raster fonts for the new sizes to keep them sharp. Applies the next time you press Play."},
        {"ui", "text",
          "Two limits for fonts that draw their letters while the game runs: the memory for drawn letters, and the "
          "new letters drawn in one frame. Applies when the project opens next."},
        {"ui/text", "dynamic_pool_pages",
          "The memory for letters drawn while the game runs. Raise it when the Console asks for more."},
        {"ui/text", "rasterise_per_frame",
          "How many new letters can be drawn in one frame. Lower it to spread the work over more frames."},
        // runtime_components
        {"runtime_components", "",
          "A file this exported game may load, or a part it takes from the player's PC. The export writes this list."},
        // layers
        {"layers", "",
          "The name of this layer, whose number is on the left. Entities are put into a layer in the Inspector, and "
          "scripts find a layer's entities by its number."},
    }};

    // Preferences, by their member of editor.preferences.get.
    inline constexpr std::array<help_entry, 12> PREFERENCE_TEXTS = {{
        {"", "graphicsBackend",
          "What the editor draws with. Applies when the editor starts next or a project opens. If this PC lacks it, "
          "the editor uses another one."},
        {"", "gpuValidation",
          "Checks the editor's use of the graphics card and slows it down. Turn it on only to look into a graphics "
          "problem. Applies when the editor starts next or a project opens."},
        {"", "boxSelection",
          "What a box drawn in the Scene view selects."},
        {"", "preciseIntersect",
          "With Intersect, check mesh triangles and visible sprite pixels where the box crosses an object."},
        {"", "matchGameExposure",
          "Shows the Scene view as bright as the game camera's picture. Off, the view keeps its own brightness."},
        {"", "rotationForm",
          "How the Inspector shows rotations. A row where you chose another form keeps it."},
        {"", "colourForm",
          "How the Inspector shows colours. A row where you chose another form keeps it."},
        {"", "undoSteps",
          "How many changes you can undo. Lowering it can drop older ones at once."},
        {"", "undoSizeMib",
          "How much space the undo history may take, in memory and on disk together. Lowering it can drop older "
          "changes at once."},
        {"", "warnUnrecorded",
          "Asks before a change that is too large to undo. A change that deletes something always asks."},
        {"", "activeTheme",
          "The colours, fonts, and sizes of the whole editor."},
        {"", "codeLigatures",
          "Joins some characters into one sign where the editor shows code, such as an arrow."},
    }};
}
