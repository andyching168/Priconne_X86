//! Android Input classes: InputEvent, MotionEvent, KeyEvent, KeyCharacterMap, InputDevice, InputManager.

use alloc::vec;

use crate::registry::ClassRegistry;
use crate::types::*;

/// Backing state for `android/view/MotionEvent`.
#[derive(Debug, Clone)]
pub struct MotionEventState {
    pub action: i32,
    pub pointer_id: i32,
    pub x: f32,
    pub y: f32,
    pub event_time: i64,
    pub source: i32,
    pub pressure: f32,
    pub tool_type: i32,
}

impl Default for MotionEventState {
    fn default() -> Self {
        Self {
            action: 0,
            pointer_id: 0,
            x: 0.0,
            y: 0.0,
            event_time: 0,
            source: 4098, // InputDevice.SOURCE_TOUCHSCREEN
            pressure: 1.0,
            tool_type: 1, // MotionEvent.TOOL_TYPE_FINGER
        }
    }
}

/// Backing state for `android/view/KeyEvent`.
#[derive(Debug, Clone, Default)]
pub struct KeyEventState {
    pub action: i32,
    pub key_code: i32,
    pub meta_state: i32,
    pub device_id: i32,
}

pub const KEYCODE_VOLUME_UP: i32 = 24;
pub const KEYCODE_VOLUME_DOWN: i32 = 25;
pub const KEYCODE_ZOOM_OUT: i32 = 169;

const META_SHIFT_MASK: i32 = 0x01 | 0x40 | 0x80;

/// Basic Android keycode -> Unicode codepoint mapping.
pub fn keycode_to_unicode(key_code: i32, meta_state: i32) -> i32 {
    let shift = (meta_state & META_SHIFT_MASK) != 0;
    let ch: Option<char> = match key_code {
        // KEYCODE_0..=KEYCODE_9 (7..=16)
        7 => Some(if shift { ')' } else { '0' }),
        8 => Some(if shift { '!' } else { '1' }),
        9 => Some(if shift { '@' } else { '2' }),
        10 => Some(if shift { '#' } else { '3' }),
        11 => Some(if shift { '$' } else { '4' }),
        12 => Some(if shift { '%' } else { '5' }),
        13 => Some(if shift { '^' } else { '6' }),
        14 => Some(if shift { '&' } else { '7' }),
        15 => Some(if shift { '*' } else { '8' }),
        16 => Some(if shift { '(' } else { '9' }),
        // KEYCODE_A..=KEYCODE_Z (29..=54)
        29..=54 => {
            let base = if shift { b'A' } else { b'a' };
            Some((base + (key_code - 29) as u8) as char)
        }
        55 => Some(if shift { '<' } else { ',' }),
        56 => Some(if shift { '>' } else { '.' }),
        61 => Some('\t'),
        62 => Some(' '),
        66 => Some('\n'),
        68 => Some(if shift { '~' } else { '`' }),
        69 => Some(if shift { '_' } else { '-' }),
        70 => Some(if shift { '+' } else { '=' }),
        71 => Some(if shift { '{' } else { '[' }),
        72 => Some(if shift { '}' } else { ']' }),
        73 => Some(if shift { '|' } else { '\\' }),
        74 => Some(if shift { ':' } else { ';' }),
        75 => Some(if shift { '"' } else { '\'' }),
        76 => Some(if shift { '?' } else { '/' }),
        77 => Some('@'),
        _ => None,
    };
    ch.map(|c| c as i32).unwrap_or(0)
}

pub fn register_classes(reg: &mut ClassRegistry) {
    // 1. android/view/InputEvent
    reg.register(ClassBuilder::new("android/view/InputEvent").build());

    // 2. android/view/MotionEvent
    reg.register(
        ClassBuilder::new("android/view/MotionEvent")
            .super_class("android/view/InputEvent")
            .static_method(
                "obtain",
                "(Landroid/view/MotionEvent;)Landroid/view/MotionEvent;",
                |rt, _, args| {
                    let src = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
                    let cloned = rt
                        .with_instance::<MotionEventState, _>(src, |s| s.clone())
                        .unwrap_or_default();
                    let h = rt.new_instance("android/view/MotionEvent", cloned);
                    Ok(JniRet::Object(h))
                },
            )
            .method("getSource", "()I", |rt, this, _| {
                let v = rt
                    .with_instance::<MotionEventState, _>(this, |s| s.source)
                    .unwrap_or(4098);
                Ok(JniRet::Int(v))
            })
            .method("getPointerCount", "()I", |_, _, _| Ok(JniRet::Int(1)))
            .method("getToolType", "(I)I", |rt, this, _| {
                let v = rt
                    .with_instance::<MotionEventState, _>(this, |s| s.tool_type)
                    .unwrap_or(1);
                Ok(JniRet::Int(v))
            })
            .method("getPointerId", "(I)I", |rt, this, _| {
                let v = rt
                    .with_instance::<MotionEventState, _>(this, |s| s.pointer_id)
                    .unwrap_or(0);
                Ok(JniRet::Int(v))
            })
            .method("getHistorySize", "()I", |_, _, _| Ok(JniRet::Int(0)))
            .method("getPressure", "(I)F", |rt, this, _| {
                let v = rt
                    .with_instance::<MotionEventState, _>(this, |s| s.pressure)
                    .unwrap_or(1.0);
                Ok(JniRet::Float(v))
            })
            .method("getPressure", "()F", |rt, this, _| {
                let v = rt
                    .with_instance::<MotionEventState, _>(this, |s| s.pressure)
                    .unwrap_or(1.0);
                Ok(JniRet::Float(v))
            })
            .method("getAction", "()I", |rt, this, _| {
                let v = rt
                    .with_instance::<MotionEventState, _>(this, |s| s.action)
                    .unwrap_or(0);
                Ok(JniRet::Int(v))
            })
            .method("getActionMasked", "()I", |rt, this, _| {
                let v = rt
                    .with_instance::<MotionEventState, _>(this, |s| s.action & 0xff)
                    .unwrap_or(0);
                Ok(JniRet::Int(v))
            })
            .method("getX", "(I)F", |rt, this, _| {
                let v = rt
                    .with_instance::<MotionEventState, _>(this, |s| s.x)
                    .unwrap_or(0.0);
                Ok(JniRet::Float(v))
            })
            .method("getX", "()F", |rt, this, _| {
                let v = rt
                    .with_instance::<MotionEventState, _>(this, |s| s.x)
                    .unwrap_or(0.0);
                Ok(JniRet::Float(v))
            })
            .method("getY", "(I)F", |rt, this, _| {
                let v = rt
                    .with_instance::<MotionEventState, _>(this, |s| s.y)
                    .unwrap_or(0.0);
                Ok(JniRet::Float(v))
            })
            .method("getY", "()F", |rt, this, _| {
                let v = rt
                    .with_instance::<MotionEventState, _>(this, |s| s.y)
                    .unwrap_or(0.0);
                Ok(JniRet::Float(v))
            })
            .method("getTouchMajor", "()F", |_, _, _| Ok(JniRet::Float(0.0)))
            .method("getTouchMinor", "()F", |_, _, _| Ok(JniRet::Float(0.0)))
            .method("getEventTime", "()J", |rt, this, _| {
                let v = rt
                    .with_instance::<MotionEventState, _>(this, |s| s.event_time)
                    .unwrap_or(0);
                Ok(JniRet::Long(v))
            })
            .method("recycle", "()V", |_, _, _| Ok(JniRet::Void))
            .build(),
    );

    // 3. android/view/KeyEvent
    reg.register(
        ClassBuilder::new("android/view/KeyEvent")
            .super_class("android/view/InputEvent")
            .static_field(
                "KEYCODE_VOLUME_UP",
                "I",
                |_, _| Ok(JniRet::Int(KEYCODE_VOLUME_UP)),
                None,
            )
            .static_field(
                "KEYCODE_VOLUME_DOWN",
                "I",
                |_, _| Ok(JniRet::Int(KEYCODE_VOLUME_DOWN)),
                None,
            )
            .static_field(
                "KEYCODE_ZOOM_OUT",
                "I",
                |_, _| Ok(JniRet::Int(KEYCODE_ZOOM_OUT)),
                None,
            )
            .method("getKeyCode", "()I", |rt, this, _| {
                let v = rt
                    .with_instance::<KeyEventState, _>(this, |s| s.key_code)
                    .unwrap_or(0);
                Ok(JniRet::Int(v))
            })
            .method("getDeviceId", "()I", |rt, this, _| {
                let v = rt
                    .with_instance::<KeyEventState, _>(this, |s| s.device_id)
                    .unwrap_or(0);
                Ok(JniRet::Int(v))
            })
            .method("getMetaState", "()I", |rt, this, _| {
                let v = rt
                    .with_instance::<KeyEventState, _>(this, |s| s.meta_state)
                    .unwrap_or(0);
                Ok(JniRet::Int(v))
            })
            .method("getAction", "()I", |rt, this, _| {
                let v = rt
                    .with_instance::<KeyEventState, _>(this, |s| s.action)
                    .unwrap_or(0);
                Ok(JniRet::Int(v))
            })
            .method("getUnicodeChar", "()I", |rt, this, _| {
                let v = rt
                    .with_instance::<KeyEventState, _>(this, |s| {
                        keycode_to_unicode(s.key_code, s.meta_state)
                    })
                    .unwrap_or(0);
                Ok(JniRet::Int(v))
            })
            .method("getUnicodeChar", "(I)I", |rt, this, args| {
                let meta = args.first().map(|a| a.as_int()).unwrap_or(0);
                let v = rt
                    .with_instance::<KeyEventState, _>(this, |s| {
                        keycode_to_unicode(s.key_code, meta)
                    })
                    .unwrap_or(0);
                Ok(JniRet::Int(v))
            })
            .build(),
    );

    // 4. android/view/KeyCharacterMap
    reg.register(
        ClassBuilder::new("android/view/KeyCharacterMap")
            .static_method("load", "(I)Landroid/view/KeyCharacterMap;", |rt, _, _| {
                let h = rt.get_or_init_singleton("android/view/KeyCharacterMap", |r| {
                    r.new_empty_instance("android/view/KeyCharacterMap")
                });
                Ok(JniRet::Object(h))
            })
            .method("get", "(II)I", |_, _, args| {
                let key_code = args.first().map(|a| a.as_int()).unwrap_or(0);
                let meta_state = args.get(1).map(|a| a.as_int()).unwrap_or(0);
                Ok(JniRet::Int(keycode_to_unicode(key_code, meta_state)))
            })
            .build(),
    );

    // 5. android/view/InputDevice
    reg.register(
        ClassBuilder::new("android/view/InputDevice")
            .static_method("getDeviceIds", "()[I", |rt, _, _| {
                Ok(JniRet::Object(rt.new_int_array(vec![1])))
            })
            .static_method("getDevice", "(I)Landroid/view/InputDevice;", |rt, _, _| {
                let h = rt.get_or_init_singleton("android/view/InputDevice:1", |r| {
                    r.new_empty_instance("android/view/InputDevice")
                });
                Ok(JniRet::Object(h))
            })
            .method("getSources", "()I", |_, _, _| {
                // SOURCE_TOUCHSCREEN (0x1002) | SOURCE_KEYBOARD (0x0101)
                Ok(JniRet::Int(0x1103))
            })
            .build(),
    );

    // 6. android/hardware/input/InputManager
    reg.register(
        ClassBuilder::new("android/hardware/input/InputManager")
            .method(
                "registerInputDeviceListener",
                "(Landroid/hardware/input/InputManager$InputDeviceListener;Landroid/os/Handler;)V",
                |_, _, _| Ok(JniRet::Void),
            )
            .method(
                "unregisterInputDeviceListener",
                "(Landroid/hardware/input/InputManager$InputDeviceListener;)V",
                |_, _, _| Ok(JniRet::Void),
            )
            .build(),
    );
}
