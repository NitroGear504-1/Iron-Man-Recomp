@{
    # Stage 8 keyboard and mouse profile. Every setting name and key name here
    # must exist in the ReXGlue HID module; Test-KeyboardMouseProfile.ps1
    # checks both against the SDK sources. The launcher adds these as
    # --hid.<name>=<value> options, so the profile is reversible and never
    # touches the packaged IronMan.toml.
    settings = @{
        'hid.drivers'                = 'xinput,sdl3'
        'hid.shared_pads'            = 'true'
        'hid.mnk_mode'               = 'true'
        'hid.mnk_mouse'              = 'true'
        'hid.mnk_passthrough'        = 'false'
        'hid.keybind_a'              = 'Space'
        'hid.keybind_b'              = 'Escape'
        'hid.keybind_x'              = 'X'
        'hid.keybind_y'              = 'Y'
        'hid.keybind_left_shoulder'  = 'Q'
        'hid.keybind_right_shoulder' = 'E'
        'hid.keybind_left_trigger'   = 'Z,RMB'
        'hid.keybind_right_trigger'  = 'C,LMB'
        'hid.keybind_lstick_press'   = 'F'
        'hid.keybind_rstick_press'   = 'G'
        'hid.keybind_back'           = 'Tab'
        'hid.keybind_start'          = 'Return'
        'hid.keybind_dpad_up'        = 'Up'
        'hid.keybind_dpad_down'      = 'Down'
        'hid.keybind_dpad_left'      = 'Left'
        'hid.keybind_dpad_right'     = 'Right'
        'hid.keybind_lstick_up'      = 'W'
        'hid.keybind_lstick_down'    = 'S'
        'hid.keybind_lstick_left'    = 'A'
        'hid.keybind_lstick_right'   = 'D'
        'hid.keybind_rstick_up'      = ''
        'hid.keybind_rstick_down'    = ''
        'hid.keybind_rstick_left'    = ''
        'hid.keybind_rstick_right'   = ''
        'hid.keybind_guide'          = ''
        'hid.keybind_capture'        = 'F10'
    }
}
