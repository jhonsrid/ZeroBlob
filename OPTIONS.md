# config.txt options

To try and be vaguely compatible with the existing firmware, this is all the options and whether this supports them or not.

**Yes** means that the code SHOULD support it. 

## Files and starting

| Option | Should work | |
|--|--|--|
| `kernel` | Yes |  |
| `cmdline` | Yes |  |
| `initramfs`, `ramfsfile`, `ramfsaddr` | Yes |  |
| `auto_initramfs` | Yes |  |
| `armstub` | Yes |  |
| `os_prefix`, `overlay_prefix`, `upstream_kernel` | Yes |  |
| `kernel_address`, `kernel_old`, `disable_commandline_tags` | Yes |  |
| `device_tree`, `device_tree_address`, `device_tree_end`, `dtdebug` | Yes |  |
| `dtoverlay`, `dtparam` | Yes | Failing overalys are left out. HATs overlays aren't loaded |
| `include` | Yes |  |
| `boot_delay`, `boot_delay_ms`, `bootcode_delay` | Yes |  |
| `disable_splash` | Yes |  |
| `sha256` | No |  |
| `boot_ramdisk` | No |  |
| `trial_seconds` | Yes | Only our own, see `src/vpu/trial.h` |
| `kernel_watchdog_timeout`, `kernel_watchdog_partition` | No | |
| `force_eeprom_read`, `disable_poe_fan` | No | We never look for HATs |
| `start_file`, `fixup_file`, `start_x`, `start_debug` | n/a | No such files |
| `arm_64bit`, `arm_control`, `arm_peri_high`, `enable_gic`, `otg_mode`, `boot_load_flags`, `enable_rp1_uart`, `pciex4_reset`, `os_check` | n/a | Not for RPI Zero |
| `set_reboot_arg1`, `set_reboot_order`, `bootloader_update`, `erase_eeprom`, `eeprom_write_protect` | n/a | Not for RPI Zero |
| `program_pubkey`, `revoke_devkey`, `program_rpiboot_gpio`, `program_jtag_lock` | n/a | Not for RPI Zero |

## `autoboot.txt` and filters

| Option | Should work | |
|--|--|--|
| `boot_partition`, `tryboot_a_b` | No | `autoboot.txt` isn't read |
| `[all]`, `[none]`, `[pi0]`, `[0x...]`, `[board-type=]`, `[gpio...]`, `[EDID=]`, and expressions | Yes | |
| `[tryboot]` | No | |
| `[HDMI:*]` | Yes | Only `[HDMI:0]` matches though |

## Serial port and pins

| Option | Should work | |
|--|--|--|
| `enable_uart`, `uart_2ndstage` | Yes |  |
| `gpio` | Yes |  |
| `init_uart_baud`, `init_uart_clock` | No | Strictly 115200 currently |
| `enable_jtag_gpio` | No |  |

## Memory

| Option | Should work | |
|--|--|--|
| `gpu_mem`, `gpu_mem_512`, `total_mem` | Yes | `gpu_mem` is 16 if it isn't there |
| `gpu_mem_256`, `gpu_mem_1024` | n/a | The Zero has 512 MB |
| `disable_l2cache` | No |  |

## Speed and voltage

| Option | Should work | |
|--|--|--|
| `arm_freq` | Yes | Up to 1000, the default |
| `core_freq` | Yes | 250 to 400, the default. It doesn't change while running |
| `arm_freq_min`, `force_turbo`, `initial_turbo` | Yes | |
| `over_voltage` | Yes | Up to 6, the default. Only used with `arm_freq` above 700 or `core_freq` above 250, and then the voltage stays there |
| `temp_limit` | Yes |  |
| `gpu_freq`, `h264_freq`, `isp_freq`, `v3d_freq`, `sdram_freq` | No | RAM is always at 398 MHz |
| `gpu_freq_min`, `core_freq_min`, `h264_freq_min`, `isp_freq_min`, `v3d_freq_min`, `sdram_freq_min`, `over_voltage_min`, `core_freq_fixed` | No | Only the ARM changes speed while it's running |
| `over_voltage_sdram`, `over_voltage_sdram_c`, `over_voltage_sdram_i`, `over_voltage_sdram_p` | No |  |
| `never_over_voltage`, `disable_auto_turbo`, `avoid_warnings`, `logging_level` | No |  |
| `arm_boost`, `hevc_freq`, `hevc_freq_min`, `over_voltage_delta`, `temp_soft_limit`, `power_force_3v3_pwm` | n/a | Not for RPI Zero |

## HDMI

| Option | Should work | |
|--|--|--|
| `hdmi_group`, `hdmi_mode` | Yes | Up to 1920x1200, 162 MHz and 85 Hz, and not interlaced. Used even if the screen doesn't list it |
| `hdmi_cvt`, `hdmi_timings` | Yes | With `hdmi_group=2` and `hdmi_mode=87`. Not interlaced, nor with margins or repeated pixels. In `hdmi_timings`, 1 is taken to mean a positive sync signal |
| `hdmi_safe` | Partly | 640x480 without asking the screen. Not its overscan or stronger signal |
| `hdmi_ignore_edid` | Yes | 1080p, unless there's an `hdmi_mode` |
| `hdmi_edid_file` | Yes | `edid.dat` |
| `hdmi_max_pixel_freq` | Yes | Not for an `hdmi_mode` |
| `hdmi_drive` | Yes | Linux's `vc4` driver decides for itself |
| `hdmi_pixel_encoding` | Partly | 0, 1 and 2. Not YCbCr. Linux's `vc4` driver decides for itself |
| `hdmi_force_hotplug` | Yes | Our picture is always sent. This makes Linux do so too |
| `hdmi_ignore_hotplug` | Yes | No picture or framebuffer |
| `hdmi_force_mode` | n/a | An `hdmi_mode` is always the only one |
| `disable_fw_kms_setup` | Yes | Linux is only told of a mode if it was asked for here |
| `config_hdmi_boost`, `hdmi_blanking`, `edid_content_type` | No |  |
| `hdmi_force_edid_audio`, `hdmi_ignore_edid_audio`, `hdmi_force_edid_3d` | No |  |
| `hdmi_ignore_cec_init`, `hdmi_ignore_cec`, `cec_osd_name` | No | We never use CEC. Linux can |
| `hdmi_edid_filename`, `hdmi_enable_4kp60` | n/a | For other models |

## Framebuffer

| Option | Should work | |
|--|--|--|
| `framebuffer_width`, `framebuffer_height` | Yes | Stretched to fill the screen. Until Linux's `vc4` driver takes over |
| `framebuffer_depth` | Partly | 16 or 32, which is the default |
| `max_framebuffers`, `max_framebuffer_width`, `max_framebuffer_height`, `framebuffer_priority`, `framebuffer_ignore_alpha` | No | There's one, as big as fits, and alpha is always ignored |
| `disable_overscan`, `overscan_left`, `overscan_right`, `overscan_top`, `overscan_bottom`, `overscan_scale` | No | There's never any overscan |
| `display_hdmi_rotate`, `display_rotate`, `dispmanx_offline` | No |  |

### Red and blue: `bcm2708_fb.fbswap`

This goes in `cmdline.txt`, not `config.txt`. It tells the OS which way round red and blue are in a 32-bit pixel. Ours have blue in the lowest byte, which is `bcm2708_fb.fbswap=1`. Without it, the drivers below assume the opposite, so red and blue are swapped.

You shouldn't need to set it. The firmware adds `bcm2708_fb.fbswap=1` to the kernel's command line if:

- the device tree has `/soc/fb`, and it isn't disabled. That's the older framebuffer driver: NetBSD's `genfb`, or Linux's `bcm2708_fb` (without `vc4-kms-v3d`)
- and `cmdline.txt` doesn't have `bcm2708_fb.fbswap=` already. If it does, with 0 or 1, that's left as it is

To check the colours, run this on the HDMI console (not over serial, where the colours are your terminal's own):

```sh
printf '\033[31mred \033[34mblue\033[0m\n'
```

"red" should be red, and "blue" blue. If they're the other way round, see whether `cmdline.txt` has `bcm2708_fb.fbswap=0`.

## What we don't have

| Option | Should work | |
|--|--|--|
| `sdtv_mode`, `sdtv_aspect`, `sdtv_disable_colourburst`, `enable_tvout`, `test_mode` | No | Composite video |
| `enable_dpi_lcd`, `dpi_group`, `dpi_mode`, `dpi_output_format`, `dpi_timings` | No | DPI screens. Linux's own overlays for them don't need these |
| `display_default_lcd`, `display_lcd_rotate`, `lcd_rotate`, `lcd_framerate`, `ignore_lcd`, `disable_touchscreen`, `display_auto_detect` | n/a | The Zero has no connector for them |
| `camera_auto_detect`, `disable_camera_led`, `awb_auto_is_greyworld` | No | Cameras |
| `decode_MPG2`, `decode_WVC1` | No | Video decoding |
| `audio_pwm_mode`, `disable_audio_dither`, `enable_audio_dither`, `pwm_sample_bits` | No | Broadcom's analogue sound. HDMI sound is through `vc4-kms-v3d` |
