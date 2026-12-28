/*
    SPDX-FileCopyrightText: 2026 Alex Aralis

    SPDX-License-Identifier: GPL-2.0-or-later
*/

// Liquid Glass Tuning: the liquid in KRunner's glass and the Liquid Glass styles' glass, live. Each change
// goes to ~/.config/plasma-glassrc within a tenth of a second, and plasma-glass's KWin takes it at once. While
// this is open (and "Keep stirring" is on), KRunner's liquid is stirred all the time and KRunner stays open
// when you click here: open it (Meta+Space) and tune beside it.
//   qml6 -a widget plasma-glass-tune.qml        (install.sh installs it as plasma-glass-tune)
pragma ComponentBehavior: Bound

import QtCore
import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import org.kde.plasma.plasma5support as P5Support

Kirigami.ApplicationWindow {
    id: window
    title: "Liquid Glass Tuning"
    width: Kirigami.Units.gridUnit * 34
    height: Kirigami.Units.gridUnit * 46
    minimumWidth: Kirigami.Units.gridUnit * 26
    minimumHeight: Kirigami.Units.gridUnit * 20

    Settings {
        id: store
        location: StandardPaths.writableLocation(StandardPaths.ConfigLocation) + "/plasma-glassrc"
    }

    // changes go out together, at most ten times a second, so a drag reaches KRunner and KWin as it goes
    property var pending: ({})
    function put(key: string, value: var): void {
        pending[key] = value;
        if (!flush.running) {
            flush.start();
        }
    }
    function write(): void {
        for (const key in pending) {
            store.setValue(key, pending[key]);
        }
        pending = {};
        store.sync();
    }
    Timer {
        id: flush
        interval: 100
        onTriggered: window.write()
    }

    // which Liquid Glass style is in use (dark, dark-frost or light), and switching it: plasma-glass-mode, which
    // says the one in use when it's done
    P5Support.DataSource {
        id: mode
        engine: "executable"
        readonly property string command: decodeURIComponent(StandardPaths.writableLocation(StandardPaths.HomeLocation)
            .toString().replace("file://", "")) + "/.local/bin/plasma-glass-mode"
        property string current
        property bool busy: false
        function run(argument: string): void {
            if (!busy) {
                busy = true;
                connectSource("'" + command + "' " + argument);
            }
        }
        function set(style: string): void {
            run(style);
            current = style;
        }
        onNewData: (source, data) => {
            disconnectSource(source);
            busy = false;
            const said = data["stdout"].trim();
            if (said || source.endsWith(" current")) {
                current = said;
            } else {  // it didn't switch
                run("current");
            }
        }
        Component.onCompleted: run("current")
    }
    // it may have been switched elsewhere meanwhile
    onActiveChanged: if (active) {
        mode.run("current");
    }

    // KRunner is stirred and stays open while this heartbeat is fresh: it runs out 5 s after the last one, so
    // a crash here doesn't leave KRunner stirring
    Timer {
        interval: 2000
        repeat: true
        triggeredOnStart: true
        running: keepStirring.checked
        onTriggered: window.put("Ripple/tuning", Math.round(Date.now() / 1000) + 5)
        onRunningChanged: if (!running) {
            window.put("Ripple/tuning", 0);
        }
    }
    onClosing: {
        put("Ripple/tuning", 0);
        write();
    }

    property list<Item> tuners
    function resetAll(): void {
        for (const tuner of tuners) {
            tuner.set(tuner.fallback);
        }
        side.set(0);
        stir.set(0);
        followPointer.set(false);
        sheets.set(true);
        arrive.set(0);
        osd.set(0);
        save.set(0);
    }

    // one setting: a slider, its value, and a button back to its default
    component Tuner: RowLayout {
        id: tuner
        required property string key
        required property real fallback
        property real from: 0
        property real to: 1
        property real stepSize: 0
        property int decimals: 0
        property string unit: ""
        property bool percent: false
        property real value: fallback
        function show(v: real): string {
            return percent ? Math.round(v * 100) + "%" : v.toFixed(decimals) + (unit ? " " + unit : "");
        }
        function set(v: real): void {
            value = v;
            window.put(key, v);
        }
        // to the step, done here: a slider with a step draws a tick for each
        function snap(v: real): real {
            return stepSize > 0 ? Number((Math.round(v / stepSize) * stepSize).toFixed(6)) : v;
        }
        // the stored settings are read once everything is made: any earlier, `store` has no location yet, and
        // gives the defaults
        Component.onCompleted: {
            value = Number(store.value(key, fallback));
            window.tuners.push(tuner);
        }
        spacing: Kirigami.Units.smallSpacing
        QQC2.Slider {
            Layout.fillWidth: true
            Layout.minimumWidth: Kirigami.Units.gridUnit * 10
            from: tuner.from
            to: tuner.to
            value: tuner.value
            onMoved: tuner.set(tuner.snap(value))
        }
        QQC2.Label {
            Layout.preferredWidth: Kirigami.Units.gridUnit * 4
            horizontalAlignment: Text.AlignRight
            text: tuner.show(tuner.value)
        }
        QQC2.ToolButton {
            icon.name: "edit-reset"
            display: QQC2.AbstractButton.IconOnly
            text: "Back to " + tuner.show(tuner.fallback)
            enabled: Math.abs(tuner.value - tuner.fallback) > 1e-6
            onClicked: tuner.set(tuner.fallback)
            QQC2.ToolTip.text: text
            QQC2.ToolTip.visible: hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }
    }
    // a note under a setting
    component Hint: QQC2.Label {
        Layout.fillWidth: true
        Layout.maximumWidth: Kirigami.Units.gridUnit * 22
        wrapMode: Text.Wrap
        font: Kirigami.Theme.smallFont
        opacity: 0.75
    }

    pageStack.initialPage: Kirigami.ScrollablePage {
        title: "Liquid Glass Tuning"
        actions: [
            Kirigami.Action {
                text: "Reset All"
                icon.name: "edit-reset"
                onTriggered: window.resetAll()
            }
        ]
        header: Kirigami.InlineMessage {
            visible: true
            position: Kirigami.InlineMessage.Position.Header
            text: "Changes apply as you move the sliders. Open KRunner (Meta+Space) to see them; it stays open, and stirred, while you work here."
        }

        Kirigami.FormLayout {
            RowLayout {
                Kirigami.FormData.label: "Style:"
                spacing: Kirigami.Units.largeSpacing
                enabled: !mode.busy
                Repeater {
                    model: [
                        { style: "dark", name: "Dark" },
                        { style: "dark-frost", name: "Dark Frost" },
                        { style: "light", name: "Light" }
                    ]
                    QQC2.RadioButton {
                        required property var modelData
                        text: modelData.name
                        checked: mode.current === modelData.style
                        onClicked: mode.set(modelData.style)
                    }
                }
            }
            Hint { text: "Switches the whole desktop, colours and icons too. Each style's own glass has its settings further down." }
            QQC2.Switch {
                id: keepStirring
                Kirigami.FormData.label: "KRunner:"
                text: "Keep stirring while this is open"
                checked: true
            }
            Kirigami.Separator {
                Kirigami.FormData.isSection: true
                Kirigami.FormData.label: "Light on the rim"
            }
            QQC2.Switch {
                id: followPointer
                Kirigami.FormData.label: "Light:"
                text: "Comes from the pointer"
                Component.onCompleted: checked = String(store.value("Rim/followPointer", "false")) === "true"
                function set(on: bool): void {
                    checked = on;
                    window.put("Rim/followPointer", on);
                }
                onToggled: set(checked)
            }
            Hint { text: "Every glass edge lights up where it faces the pointer, and the light moves along the rims with it. Off, it comes from a fixed side, as set here. The laptop's battery lasts a little longer with it off: moving the pointer redraws the glass." }
            Tuner {
                Kirigami.FormData.label: "Fixed light from:"
                enabled: !followPointer.checked
                key: "Rim/angle"; fallback: -45; from: -180; to: 180; stepSize: 5; unit: "°"
            }
            Hint { text: "0 is straight above, -45 the top left, 45 the top right." }
            Tuner {
                Kirigami.FormData.label: "Brightness:"
                key: "Rim/strength"; fallback: 1; from: 0; to: 2; stepSize: 0.05; percent: true
            }
            Tuner {
                Kirigami.FormData.label: "Far side:"
                key: "Rim/opposite"; fallback: 0.5; from: 0; to: 1; stepSize: 0.05; percent: true
            }
            Hint { text: "How much of the light shows again on the edges facing away from it, where it leaves the glass." }
            Tuner {
                Kirigami.FormData.label: "Line width:"
                key: "Rim/width"; fallback: 1.2; from: 0.5; to: 4; stepSize: 0.1; decimals: 1; unit: "px"
            }

            Kirigami.Separator {
                Kirigami.FormData.isSection: true
                Kirigami.FormData.label: "Readability"
            }
            Tuner {
                Kirigami.FormData.label: "Dim bright views:"
                key: "Glass/dim"; fallback: 1; from: 0; to: 1; stepSize: 0.05; percent: true
            }
            Hint { text: "On the dark glasses, what's behind is dimmed where it's so bright (a white window) that the light text wouldn't read. At 0% it shows as it is. Darker views are never changed." }

            Kirigami.Separator {
                Kirigami.FormData.isSection: true
                Kirigami.FormData.label: "Programs' windows"
            }
            QQC2.Switch {
                id: sheets
                Kirigami.FormData.label: "Glass:"
                text: "KDE's programs and settings"
                Component.onCompleted: checked = String(store.value("Windows/enabled", "true")) === "true"
                function set(on: bool): void {
                    checked = on;
                    window.put("Windows/enabled", on);
                }
                onToggled: set(checked)
            }
            Hint { text: "Windows, title bars and menus of System Settings, Dolphin, Konsole, Kate, KCalc and others, the file dialogs, a widget's or the panel's settings, and the menus a right click on the panel or the desktop opens. A program that's running changes the look of its lists as it's opened again. Not Gwenview, Okular and Spectacle: pictures would be see-through where they have a window's background colour." }
            Tuner {
                Kirigami.FormData.label: "Tint:"
                enabled: sheets.checked
                key: "Windows/tint"; fallback: 0.62; from: 0.2; to: 1; stepSize: 0.02; percent: true
            }
            Hint { text: "How much of the window's own background colour lies over the glass. Less, and more shows through; more, and text is easier to read." }
            Tuner {
                Kirigami.FormData.label: "Corners:"
                enabled: sheets.checked
                key: "Windows/radius"; fallback: 20; from: 0; to: 40; stepSize: 1; unit: "px"
            }

            Kirigami.Separator {
                Kirigami.FormData.isSection: true
                Kirigami.FormData.label: "Shape"
            }
            Tuner {
                Kirigami.FormData.label: "Soft corners:"
                key: "Shape/soft"; fallback: 1; from: 0; to: 1; stepSize: 0.05; percent: true
            }
            Hint { text: "At 0% the corners are plain quarter circles. Softer, the edge starts to turn earlier and light runs round it without a break." }
            Tuner {
                Kirigami.FormData.label: "Stretch:"
                key: "Shape/stretch"; fallback: 1; from: 0; to: 1.5; stepSize: 0.05; percent: true
            }
            Hint { text: "How far the glass's edges trail behind as it moves, and wobble as it stops. At 0% it stays stiff." }
            Tuner {
                Kirigami.FormData.label: "Popups join:"
                key: "Shape/merge"; fallback: 0; from: 0; to: 1; stepSize: 0.05; percent: true
            }
            Hint { text: "Above 0%, notifications next to each other run together as they come and move, and let go of each other as they settle. At 0% they keep clear of each other. Run plasma-glass-test-notifications to see it." }
            QQC2.ComboBox {
                id: arrive
                Kirigami.FormData.label: "Coming and going:"
                readonly property var keys: ["split", "bubble", "slide"]
                model: ["Splitting off the edge", "As a bubble", "Sliding (KWin's own)"]
                Component.onCompleted: currentIndex = Math.max(0, keys.indexOf(String(store.value("Shape/arrive", "split"))))
                function set(index: int): void {
                    currentIndex = index;
                    window.put("Shape/arrive", keys[index]);
                }
                onActivated: index => set(index)
            }
            Hint { text: "Notifications, KRunner, the launcher and the tray's popups. Splitting off: a drop bulges out of the panel or the screen's side, stays joined to it by a neck and pinches off, like a cell dividing; closing, it goes back in. As a bubble: it swells up where the window is. Sliding: in from the screen's edge (and KRunner grows a little)." }
            Tuner {
                Kirigami.FormData.label: "Speed:"
                enabled: arrive.currentIndex < 2
                key: "Shape/speed"; fallback: 1; from: 0.4; to: 2; stepSize: 0.05; percent: true
            }
            Tuner {
                Kirigami.FormData.label: "Lets go after:"
                enabled: arrive.currentIndex === 0
                key: "Shape/letGo"; fallback: 0.58; from: 0.4; to: 1.2; stepSize: 0.02; decimals: 2; unit: "s"
            }
            Hint { text: "When the neck between a popup and what it splits off has pinched off (at 100% speed)." }
            Tuner {
                Kirigami.FormData.label: "Foot:"
                enabled: arrive.currentIndex === 0
                key: "Shape/foot"; fallback: 1; from: 0; to: 2; stepSize: 0.05; percent: true
            }
            Hint { text: "How far the glass flares out where it stands on the panel or the screen's side, before it lets go." }

            QQC2.ComboBox {
                id: osd
                Kirigami.FormData.label: "Volume and brightness:"
                readonly property var keys: ["third", "top", "panel", "kde"]
                model: ["Upper third of the screen", "Top of the screen", "Above the panel", "Where KDE has it"]
                Component.onCompleted: {
                    const saved = String(store.value("Shape/osd", "third"));
                    currentIndex = Math.max(0, keys.indexOf(saved === "false" ? "kde" : saved));
                }
                function set(index: int): void {
                    currentIndex = index;
                    window.put("Shape/osd", keys[index]);
                }
                onActivated: index => set(index)
            }
            Hint { text: "Where their popup shows. In the upper third and at the top it comes down from the screen's top edge, above the panel it comes out of that; its liquid is thrown up or down the bar with each step. KDE has it two thirds down the screen, and there it swells up in place." }

            Kirigami.Separator {
                Kirigami.FormData.isSection: true
                Kirigami.FormData.label: "Battery"
            }
            QQC2.ComboBox {
                id: save
                Kirigami.FormData.label: "Go easy on it:"
                readonly property var keys: ["profile", "battery", "always", "never"]
                model: ["In Power Save mode", "Whenever on battery", "Always", "Never"]
                Component.onCompleted: currentIndex = Math.max(0, keys.indexOf(String(store.value("Power/save", "profile"))))
                function set(index: int): void {
                    currentIndex = index;
                    window.put("Power/save", keys[index]);
                }
                onActivated: index => set(index)
            }
            Hint { text: "The light keeps to its fixed side then, so moving the pointer doesn't redraw the glass, and the liquid comes to rest sooner." }

            Kirigami.Separator {
                Kirigami.FormData.isSection: true
                Kirigami.FormData.label: "KRunner's liquid"
            }
            Hint { text: "KRunner's glass holds a liquid, simulated: while KRunner is busy a stretch of its rim pushes into it again and again, and when you move KRunner, or its dropdown opens or closes, the liquid sloshes. What's behind the glass bends under its waves." }

            Kirigami.Separator {
                Kirigami.FormData.isSection: true
                Kirigami.FormData.label: "Ripples"
            }
            Tuner {
                Kirigami.FormData.label: "Speed:"
                key: "Ripple/speed"; fallback: 120; from: 20; to: 400; stepSize: 5; unit: "px/s"
            }
            Tuner {
                Kirigami.FormData.label: "Width:"
                key: "Ripple/width"; fallback: 21; from: 4; to: 80; stepSize: 1; unit: "px"
            }
            Hint { text: "Half the width of the wave each push makes: wider, and the rim takes longer to push in." }
            Tuner {
                Kirigami.FormData.label: "A push every:"
                key: "Ripple/interval"; fallback: 1.2; from: 0.3; to: 5; stepSize: 0.1; decimals: 1; unit: "s"
            }
            Tuner {
                Kirigami.FormData.label: "Damping:"
                key: "Ripple/damping"; fallback: 36; from: 1; to: 120; stepSize: 1; unit: "s"
            }
            Hint { text: "How long the ripples take to fall to about a third of their height, on their own." }
            Tuner {
                Kirigami.FormData.label: "Rim reflection:"
                key: "Ripple/reflection"; fallback: 0.3; from: 0; to: 1; stepSize: 0.05; percent: true
            }
            Hint { text: "How much of a ripple the rim sends back; the rest soaks into it. At 100% they bounce around the glass until they die down." }
            Tuner {
                Kirigami.FormData.label: "Amplitude:"
                key: "Ripple/amplitude"; fallback: 1; from: 0; to: 2; stepSize: 0.05; decimals: 2
            }
            Hint { text: "How far a wave's steepest slope leans the glass, against the bevel at its edge (1); goes for the sloshing too." }
            Tuner {
                Kirigami.FormData.label: "Colour split:"
                key: "Ripple/aberration"; fallback: 3; from: 0; to: 10; stepSize: 0.5; decimals: 1; unit: "px"
            }
            Hint { text: "Each way, where a wave leans the glass fully (the bevel's is set below)." }
            Tuner {
                Kirigami.FormData.label: "Breeze:"
                key: "Ripple/chop"; fallback: 0.3; from: 0; to: 1.5; stepSize: 0.05; decimals: 2
            }
            Hint { text: "While KRunner is busy, gusts press on the surface here and there, coming and going, and raise small waves all over." }
            Tuner {
                Kirigami.FormData.label: "Gust size:"
                key: "Ripple/chopScale"; fallback: 40; from: 8; to: 120; stepSize: 1; unit: "px"
            }
            Tuner {
                Kirigami.FormData.label: "Jitter:"
                key: "Ripple/jitter"; fallback: 0.6; from: 0; to: 1; stepSize: 0.05; decimals: 2
            }
            Hint { text: "No two pushes alike: each lands a little up or down the side, comes a little early or late, and pushes harder or softer, longer or shorter." }

            Kirigami.Separator {
                Kirigami.FormData.isSection: true
                Kirigami.FormData.label: "Where the pushes land"
            }
            QQC2.ComboBox {
                id: stir
                Kirigami.FormData.label: "Stir by:"
                readonly property var keys: ["push", "press"]
                model: ["Pushing the rim in", "Pressing on the surface"]
                Component.onCompleted: currentIndex = Math.max(0, keys.indexOf(String(store.value("Ripple/stir", "push"))))
                function set(index: int): void {
                    currentIndex = index;
                    window.put("Ripple/stir", keys[index]);
                }
                onActivated: index => set(index)
            }
            Hint { text: "A stretch of the rim pushes in and eases back out; or a press on the surface just inside it, which rings out in circles." }
            QQC2.ComboBox {
                id: side
                Kirigami.FormData.label: "Side:"
                readonly property var keys: ["left", "right", "top", "bottom"]
                model: ["Left", "Right", "Top", "Bottom"]
                Component.onCompleted: currentIndex = Math.max(0, keys.indexOf(String(store.value("Ripple/side", "left"))))
                function set(index: int): void {
                    currentIndex = index;
                    window.put("Ripple/side", keys[index]);
                }
                onActivated: index => set(index)
            }
            Tuner {
                Kirigami.FormData.label: "Position:"
                key: "Ripple/position"; fallback: 1 / 3; from: 0; to: 1; stepSize: 0.01; percent: true
            }
            Hint { text: "Left or right: beside the search field while the dropdown is collapsed, and this far down once results show (never above the search field). Top or bottom: this far across." }
            Tuner {
                Kirigami.FormData.label: "Push width:"
                key: "Ripple/strike"; fallback: 1; from: 1; to: 300; stepSize: 1; unit: "px"
            }
            Hint { text: "How much of the side pushes in as one (the rest bows in less, the further along); wider, and the wave sets out as a flatter front." }

            Kirigami.Separator {
                Kirigami.FormData.isSection: true
                Kirigami.FormData.label: "Momentum"
            }
            Tuner {
                Kirigami.FormData.label: "Momentum:"
                key: "Ripple/momentum"; fallback: 1; from: 0; to: 2; stepSize: 0.05; decimals: 2
            }
            Hint { text: "How much the liquid sloshes when the glass moves or grows: KRunner dragged or its dropdown opening, a popup sliding up, the panel docking. It lags behind as the glass speeds up and runs on as it stops. Works when KRunner isn't busy too. The ripples it stirs are as wide as the pushes' (Width)." }
            Tuner {
                Kirigami.FormData.label: "Slosh speed:"
                key: "Ripple/sloshSpeed"; fallback: 900; from: 200; to: 2000; stepSize: 50; unit: "px/s"
            }
            Hint { text: "How fast the long waves run, as in a deeper liquid: faster, and it rocks back and forth quicker." }
            Tuner {
                Kirigami.FormData.label: "Slosh damping:"
                key: "Ripple/sloshDamping"; fallback: 1.5; from: 0.3; to: 6; stepSize: 0.1; decimals: 1; unit: "s"
            }
            Hint { text: "How long the sloshing takes to die down to about a third, along the glass. Across thin glass (KRunner without results, the panel) it dies down as much faster as the glass is thinner." }

            Kirigami.Separator {
                Kirigami.FormData.isSection: true
                Kirigami.FormData.label: "Clicks"
            }
            Tuner {
                Kirigami.FormData.label: "Click press:"
                key: "Ripple/click"; fallback: 1; from: 0; to: 3; stepSize: 0.05; decimals: 2
            }
            Hint { text: "How hard a click presses down on the liquid of the glass it lands on (the panel, its popups, KRunner): a dimple under the pointer while the button is held, dragged through the liquid with it, rings as it's pressed and let go. 0: clicks don't stir it." }
            Tuner {
                Kirigami.FormData.label: "Click width:"
                key: "Ripple/clickWidth"; fallback: 24; from: 4; to: 80; stepSize: 1; unit: "px"
            }
            Hint { text: "How wide the press is. Under Liquid Glass Light's heavier frost, narrow ones blur away." }

            Kirigami.Separator {
                Kirigami.FormData.isSection: true
                Kirigami.FormData.label: "Shore and floor"
            }
            Tuner {
                Kirigami.FormData.label: "Shore bends:"
                key: "Ripple/shore"; fallback: 8; from: 0; to: 30; stepSize: 1; unit: "px"
            }
            Hint { text: "How far the liquid's edge wanders, a little in from the rim, so the waves it sends off and sends back aren't straight. 0 follows the rim." }
            Tuner {
                Kirigami.FormData.label: "Shore bend length:"
                key: "Ripple/shoreScale"; fallback: 120; from: 30; to: 400; stepSize: 5; unit: "px"
            }
            Tuner {
                Kirigami.FormData.label: "Uneven floor:"
                key: "Ripple/floor"; fallback: 0.35; from: 0; to: 0.8; stepSize: 0.05; percent: true
            }
            Hint { text: "How much deeper and shallower the liquid gets. Waves run faster where it's deeper, so their fronts bend as they cross. 0 is a flat floor." }
            Tuner {
                Kirigami.FormData.label: "Floor swell length:"
                key: "Ripple/floorScale"; fallback: 220; from: 50; to: 800; stepSize: 10; unit: "px"
            }

            Kirigami.Separator {
                Kirigami.FormData.isSection: true
                Kirigami.FormData.label: "Glass (dark Liquid Glass)"
            }
            Tuner {
                Kirigami.FormData.label: "Frost:"
                key: "Glass/frost"; fallback: 2; from: 1; to: 15; stepSize: 1
            }
            Hint { text: "Blur strength, as in KWin's Blur settings (15 is the heaviest); never more than yours there." }
            Tuner {
                Kirigami.FormData.label: "Bevel width:"
                key: "Glass/bevelWidth"; fallback: 24; from: 4; to: 60; stepSize: 1; unit: "px"
            }
            Tuner {
                Kirigami.FormData.label: "Refraction:"
                key: "Glass/refraction"; fallback: 9; from: 0; to: 30; stepSize: 0.5; decimals: 1; unit: "px"
            }
            Hint { text: "How far in what's behind is seen at the very edge; past half the bevel's width the view folds over." }
            Tuner {
                Kirigami.FormData.label: "Colour split:"
                key: "Glass/dispersion"; fallback: 2; from: 0; to: 8; stepSize: 0.5; decimals: 1; unit: "px"
            }
            Tuner {
                Kirigami.FormData.label: "Sharpness:"
                key: "Glass/sharpness"; fallback: 1; from: 0; to: 1; stepSize: 0.05; decimals: 2
            }
            Hint { text: "How much of what's behind shows sharp at the rim, rather than frosted." }

            Kirigami.Separator {
                Kirigami.FormData.isSection: true
                Kirigami.FormData.label: "Liquid Glass Light"
            }
            Hint { text: "The waves go beneath the frost here: what's behind bends under them, and an etched diffraction foil lights up in shards of colour where they crest; then the frost softens it all." }
            Tuner {
                Kirigami.FormData.label: "Frost:"
                key: "Light/frost"; fallback: 5; from: 1; to: 15; stepSize: 1
            }
            Hint { text: "Blur strength over the waves, as in KWin's Blur settings; never more than yours there." }
            Tuner {
                Kirigami.FormData.label: "Refraction:"
                key: "Light/refraction"; fallback: 16; from: 0; to: 40; stepSize: 0.5; decimals: 1; unit: "px"
            }
            Hint { text: "How far what's behind bends beneath the frost, where a wave leans fully." }
            Tuner {
                Kirigami.FormData.label: "Diffraction:"
                key: "Light/diffraction"; fallback: 1.2; from: 0; to: 3; stepSize: 0.05; decimals: 2
            }
            Hint { text: "How bright the foil's colours are where the waves crest." }
            Tuner {
                Kirigami.FormData.label: "Etch size:"
                key: "Light/etch"; fallback: 32; from: 4; to: 120; stepSize: 1; unit: "px"
            }
            Hint { text: "The size of the foil's shards of colour. Under heavier frost they need to be bigger to show apart." }
            Tuner {
                Kirigami.FormData.label: "Saturation:"
                key: "Light/saturation"; fallback: 0.8; from: 0; to: 1; stepSize: 0.05; decimals: 2
            }
            Tuner {
                Kirigami.FormData.label: "Bevel width:"
                key: "Light/bevelWidth"; fallback: 24; from: 4; to: 60; stepSize: 1; unit: "px"
            }
            Tuner {
                Kirigami.FormData.label: "Bevel refraction:"
                key: "Light/bevelRefraction"; fallback: 0; from: 0; to: 30; stepSize: 0.5; decimals: 1; unit: "px"
            }
            Tuner {
                Kirigami.FormData.label: "Bevel colour split:"
                key: "Light/bevelDispersion"; fallback: 0; from: 0; to: 8; stepSize: 0.5; decimals: 1; unit: "px"
            }
            Tuner {
                Kirigami.FormData.label: "Bevel sharpness:"
                key: "Light/bevelSharpness"; fallback: 0; from: 0; to: 1; stepSize: 0.05; decimals: 2
            }
            Hint { text: "Liquid Glass Light is flat by default; give it a bevel like the dark glass's here." }

            Kirigami.Separator {
                Kirigami.FormData.isSection: true
                Kirigami.FormData.label: "Liquid Glass Dark Frost"
            }
            Hint { text: "Liquid Glass Light's glass in the dark: the same frost, with the waves and the foil beneath it, under a dark tint." }
            Tuner {
                Kirigami.FormData.label: "Frost:"
                key: "DarkFrost/frost"; fallback: 5; from: 1; to: 15; stepSize: 1
            }
            Hint { text: "Blur strength over the waves, as in KWin's Blur settings; never more than yours there." }
            Tuner {
                Kirigami.FormData.label: "Refraction:"
                key: "DarkFrost/refraction"; fallback: 16; from: 0; to: 40; stepSize: 0.5; decimals: 1; unit: "px"
            }
            Tuner {
                Kirigami.FormData.label: "Diffraction:"
                key: "DarkFrost/diffraction"; fallback: 1.2; from: 0; to: 3; stepSize: 0.05; decimals: 2
            }
            Tuner {
                Kirigami.FormData.label: "Etch size:"
                key: "DarkFrost/etch"; fallback: 32; from: 4; to: 120; stepSize: 1; unit: "px"
            }
            Tuner {
                Kirigami.FormData.label: "Saturation:"
                key: "DarkFrost/saturation"; fallback: 1; from: 0; to: 1; stepSize: 0.05; decimals: 2
            }
            Hint { text: "Fully saturated by default: against the dark, Light's 80% comes out a little paler and greyer." }
            Tuner {
                Kirigami.FormData.label: "Bevel width:"
                key: "DarkFrost/bevelWidth"; fallback: 24; from: 4; to: 60; stepSize: 1; unit: "px"
            }
            Tuner {
                Kirigami.FormData.label: "Bevel refraction:"
                key: "DarkFrost/bevelRefraction"; fallback: 0; from: 0; to: 30; stepSize: 0.5; decimals: 1; unit: "px"
            }
            Tuner {
                Kirigami.FormData.label: "Bevel colour split:"
                key: "DarkFrost/bevelDispersion"; fallback: 0; from: 0; to: 8; stepSize: 0.5; decimals: 1; unit: "px"
            }
            Tuner {
                Kirigami.FormData.label: "Bevel sharpness:"
                key: "DarkFrost/bevelSharpness"; fallback: 0; from: 0; to: 1; stepSize: 0.05; decimals: 2
            }
            Hint { text: "Flat by default too, as Light is." }
        }
    }
}
