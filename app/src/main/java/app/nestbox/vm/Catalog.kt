package app.nestbox.vm

/** Fixed lists from the design (design/README.md §2.3, §2.5), with the systems the engine boots. */
object Catalog {
    /** The engine: Wayondroid's rootless container (tawcroot + userspace binder + gfxstream). */
    const val MODERN = "modern"

    data class Mode(val id: String, val name: String, val sub: String)

    /** Where a ROM comes from: a direct file, or the user's own file. */
    sealed interface Source {
        data class File(val url: String, val sha256: String, val bytes: Long) : Source
        /** Waydroid's own release layout: a system zip and a vendor zip, each holding one .img. */
        data class Waydroid(val system: File, val vendor: File) : Source {
            val bytes get() = system.bytes + vendor.bytes
        }
        data object Import : Source
    }

    data class Rom(
        val id: String, val engine: String, val name: String, val tag: String, val short: String,
        val sub: String, val size: String, val source: Source, val gms: Boolean = false,
        /** Guest Android API level. Below 33 there is no ANGLE, so the GPU path is off. */
        val sdk: Int = 33,
        /** Extra guest properties (applied on every start through nestbox.prop). */
        val props: List<String> = emptyList(),
        /** Guest paths removed before boot (bloat), through nestbox.remove. */
        val remove: List<String> = emptyList(),
        /** Commands run in the guest after it boots (exec). */
        val afterBoot: List<List<String>> = emptyList(),
        /** Kept for machines that already use it, but not offered for new machines. */
        val hidden: Boolean = false,
    )
    data class Preset(val id: String, val name: String, val cores: Int, val ramGb: Int, val fps: Int, val sub: String)
    data class Place(val name: String, val coords: String, val lat: Double?, val lng: Double?)
    data class Region(val code: String, val carrier: String, val mcc: String, val tz: String, val locale: String)

    val modes = listOf(
        Mode(MODERN, "Modern", "Wayondroid engine · Android 13 · several machines at once"),
    )

    /**
     * Android 16 apps a machine has no use for, deleted from its system before every boot (a no-op
     * once gone): backup, diagnostics, camera (no camera here), a second gallery, music, calendar,
     * recorder, wallpapers, webcam, wallet, screensaver, the Waydroid updater. Kept: launcher,
     * keyboard, WebView, Settings, Files, Contacts, Clock, Calculator, Glimpse, Jelly, ThemePicker.
     */
    private val A16_SLIM = listOf(
        "/system/system_ext/priv-app/Seedvault", "/system/priv-app/DeviceDiagnostics",
        "/system/system_ext/priv-app/EmergencyInfo", "/system/product/app/Aperture",
        "/system/product/app/ApertureLensLauncher", "/system/product/app/Gallery2", "/system/product/app/Twelve",
        "/system/product/app/Etar", "/system/product/app/Recorder", "/system/product/app/Backgrounds",
        "/system/priv-app/DeviceAsWebcam", "/system/system_ext/priv-app/QuickAccessWallet",
        "/system/product/app/PhotoTable", "/system/app/EasterEgg", "/system/priv-app/LiveWallpapersPicker",
        "/system/priv-app/DynamicSystemInstallationService", "/system/system_ext/priv-app/WaydroidUpdater",
    )

    /** Google apps that run in the background and are not needed for Play Store and Play Services. */
    private val A16_GOOGLE_SLIM = listOf(
        "/system/product/priv-app/Velvet", "/system/product/app/SpeechServicesByGoogle",
        "/system/product/app/talkback", "/system/product/priv-app/Wellbeing", "/system/product/priv-app/GoogleRestore",
        "/system/product/app/MarkupGoogle_v2", "/system/product/priv-app/AndroidAutoStub",
        "/system/product/app/PrebuiltExchange3Google",
    )

    val roms = listOf(
        Rom(
            "a13gapps", MODERN, "Android 13 + Google", "BETA", "13 GApps",
            "LineageOS 20 · Play Store · 1.2 GB download", "1.2 GB",
            Source.File(
                "https://github.com/yoro1836/wayondroid/releases/download/rom-GAPPS/waydroid-lineage20-gapps.vrom",
                "2c5fed8e18a9c8b5857c12bc4f0b564a7501df1ba02163c7cd052bbe6a48cc57", 1_157_079_790,
            ),
            gms = true,
        ),
        Rom(
            "a13lite", MODERN, "Android 13 Lite", "BETA", "13 Lite",
            "LineageOS 20 · no Google · 64-bit apps only · 0.8 GB download", "0.8 GB",
            // Official Waydroid build. 64-bit only: less memory, but 32-bit-only apps won't install.
            Source.Waydroid(
                Source.File("$WAYDROID/system/lineage/waydroid_arm64_only/lineage-20.0-20260927-VANILLA-waydroid_arm64_only-system.zip/download", "a7806741ea8ca5be917d0c66b031d97a60abb7a95031ca5b35c40620b6273ccd", 733_009_660),
                Source.File("$WAYDROID/vendor/waydroid_arm64_only/lineage-20.0-20260927-MAINLINE-waydroid_arm64_only-vendor.zip/download", "bd502c53ada5019e0fad3beb6feb248ce45c9ea500870f4725e0d12624baef0a", 77_357_342),
            ),
        ),
        Rom(
            "a10gapps", MODERN, "Android 10 + Google", "EXPERIMENTAL", "10 GApps",
            "LineageOS 17.1 · Play Store · 2022 build · software rendering · 1 GB download", "1 GB",
            // Official Waydroid build (its last Android 10 one). No ANGLE, so no GPU acceleration;
            // the engine was made for Android 13, so this may not boot.
            Source.Waydroid(
                Source.File("$WAYDROID/system/lineage/waydroid_arm64/lineage-17.1-20220723-GAPPS-waydroid_arm64-system.zip/download", "c8f01418cd6c7bfa3fd0f55a72a2da1225626e79b331f11dad2f0c86e63355f3", 908_680_142),
                Source.File("$WAYDROID/vendor/waydroid_arm64/lineage-17.1-20220723-MAINLINE-waydroid_arm64-vendor.zip/download", "4a40747f9a9a5ecdc7d881cf546232a9a8ff68b90ecd489a90f6d6499175da21", 79_475_718),
            ),
            gms = true, sdk = 29,
        ),
        Rom(
            "a16gapps", MODERN, "Android 16 + Google", "EXPERIMENTAL", "16 GApps",
            "LineageOS 23.2 · WayDroid-ATV build · 1.4 GB download", "1.4 GB",
            // github.com/WayDroid-ATV/waydroid-builds: the author asks not to mirror, so no NestBox copy.
            Source.Waydroid(
                Source.File("$A16/system/waydroid_arm64/lineage-23.2-20260313-GAPPS-waydroid_arm64-system.zip/download", "d1a408e13f90b4d7c1ca952c542144ee89180c8e2e3ad0fad4a5dc6e2fd19b17", 1_236_307_076),
                Source.File("$A16/vendor/waydroid_arm64/lineage-23.2-20260313-MAINLINE-waydroid_arm64-vendor.zip/download", "8b942dffd8531ccdeccedd64b5dafa6e11074ac44b428b5afcf0aa02d9d11822", 154_046_093),
            ),
            // Hidden: Android 14+ ships packed APEX modules, which the rootless engine cannot mount yet.
            gms = true, sdk = 36, remove = A16_SLIM + A16_GOOGLE_SLIM, hidden = true,
        ),
        Rom(
            "a16lite", MODERN, "Android 16 Lite", "EXPERIMENTAL", "16 Lite",
            "LineageOS 23.2 · no Google · lightest · 1.1 GB download", "1.1 GB",
            Source.Waydroid(
                Source.File("$A16/system/waydroid_arm64/lineage-23.2-20260313-VANILLA-waydroid_arm64-system.zip/download", "7f6e0c1143f5360251992bf97521b0fdb7381f7cc2d1b326bd93f30ae7f3ddd5", 927_771_924),
                Source.File("$A16/vendor/waydroid_arm64/lineage-23.2-20260313-MAINLINE-waydroid_arm64-vendor.zip/download", "8b942dffd8531ccdeccedd64b5dafa6e11074ac44b428b5afcf0aa02d9d11822", 154_046_093),
            ),
            sdk = 36, remove = A16_SLIM, hidden = true,
        ),
        Rom("a13imp", MODERN, "Import ROM", "FILE", "13 Custom", ".vrom file for Wayondroid", "local file", Source.Import),
    )

    private const val WAYDROID = "https://sourceforge.net/projects/waydroid/files/images"
    private const val A16 = "https://sourceforge.net/projects/waydroid-atv/files/images"

    val presets = listOf(
        Preset("battery", "Battery", 2, 2, 30, "2 cores · 2 GB cap · 30 fps · pauses when hidden"),
        Preset("balanced", "Balanced", 4, 3, 60, "4 cores · 3 GB cap · 60 fps"),
        Preset("perf", "Performance", 6, 4, 90, "6 cores · 4 GB cap · 90 fps · runs warmer"),
        Preset("max", "Max", 8, 6, 120, "8 cores · 6 GB cap · up to 120 fps · for 12 GB+ phones, runs hot"),
    )

    /** 720p first: every frame is copied out of the guest, and 1080p is 2.25 times the pixels. */
    val resolutions = listOf("720×1600", "900×2000", "1080×2400")

    val places = listOf(
        Place("Real location", "device GPS", null, null),
        Place("Tokyo", "35.6812, 139.7671", 35.6812, 139.7671),
        Place("London", "51.5072, -0.1276", 51.5072, -0.1276),
        Place("New York", "40.7128, -74.0060", 40.7128, -74.0060),
        Place("Dhaka", "23.8103, 90.4125", 23.8103, 90.4125),
    )

    val regions = listOf(
        Region("Off", "Real SIM", "—", "Device", "Device"),
        Region("JP", "NTT docomo", "440 / 10", "Asia/Tokyo", "ja-JP"),
        Region("US", "T-Mobile", "310 / 260", "America/New_York", "en-US"),
        Region("GB", "EE", "234 / 30", "Europe/London", "en-GB"),
        Region("BD", "Grameenphone", "470 / 01", "Asia/Dhaka", "bn-BD"),
    )

    val devices = listOf("Real device", "Xiaomi 14", "Pixel 8", "Galaxy S24")

    /** What a spoofed device reports (ro.product.*). */
    data class Identity(val brand: String, val manufacturer: String, val model: String, val device: String, val product: String)

    fun identity(device: String): Identity? = when (device) {
        "Xiaomi 14" -> Identity("Xiaomi", "Xiaomi", "23127PN0CG", "houji", "houji_global")
        "Pixel 8" -> Identity("google", "Google", "Pixel 8", "shiba", "shiba")
        "Galaxy S24" -> Identity("samsung", "samsung", "SM-S921B", "e1s", "e1sxxx")
        else -> null
    }

    /** MCC+MNC as one number ("440 / 10" -> "44010") and the SIM country for a region. */
    fun numeric(r: Region) = r.mcc.filter { it.isDigit() }
    fun country(r: Region) = r.code.lowercase(java.util.Locale.ROOT)

    /**
     * Copies of the official Waydroid downloads on NestBox's GitHub (release "roms"), tried first
     * because GitHub is much faster than SourceForge; same SHA-256 checks. WayDroid-ATV builds
     * are never copied (their author asks not to mirror).
     */
    private const val MIRROR = "https://github.com/rifatrajbd/NestBox-An-Android-Emulator-Support-Lineage-OS/releases/download/roms/"
    private val MIRRORS = mapOf(
        "$WAYDROID/system/lineage/waydroid_arm64_only/lineage-20.0-20260927-VANILLA-waydroid_arm64_only-system.zip/download" to "a13lite-system.zip",
        "$WAYDROID/vendor/waydroid_arm64_only/lineage-20.0-20260927-MAINLINE-waydroid_arm64_only-vendor.zip/download" to "a13lite-vendor.zip",
        "$WAYDROID/system/lineage/waydroid_arm64/lineage-17.1-20220723-GAPPS-waydroid_arm64-system.zip/download" to "a10gapps-system.zip",
        "$WAYDROID/vendor/waydroid_arm64/lineage-17.1-20220723-MAINLINE-waydroid_arm64-vendor.zip/download" to "a10gapps-vendor.zip",
    )

    fun mirrorOf(url: String): String? = MIRRORS[url]?.let { MIRROR + it }

    /** Old ROM ids from phase 1–2 builds map onto what exists now. */
    /** Systems that no longer exist (Classic 8.1, the Pixel Experience port) map onto Android 13. */
    fun rom(id: String) = roms.firstOrNull { it.id == id } ?: roms.first()

    fun romsFor(engine: String) = roms.filter { it.engine == engine && !it.hidden }
    fun mode(id: String) = modes.firstOrNull { it.id == id } ?: modes.first()
    fun preset(id: String) = presets.firstOrNull { it.id == id } ?: presets[1]
    fun place(name: String) = places.firstOrNull { it.name == name } ?: places.first()
    fun region(code: String) = regions.firstOrNull { it.code == code } ?: regions.first()
}
