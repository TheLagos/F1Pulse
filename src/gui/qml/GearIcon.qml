import QtQuick

// Placeholder settings gear until the owner's assets/settings_white_128.png arrives (UI-SPEC §5): eight teeth and
// a ring, drawn at the icon size in textPrimary.
Canvas {
    id: gear

    property color color: Theme.textPrimary

    width: Theme.iconSize
    height: Theme.iconSize
    onColorChanged: requestPaint()

    onPaint: {
        const ctx = getContext("2d")
        const c = width / 2
        ctx.reset()
        ctx.fillStyle = gear.color
        ctx.strokeStyle = gear.color
        ctx.translate(c, c)
        for (let i = 0; i < 8; ++i) {
            ctx.save()
            ctx.rotate(i * Math.PI / 4)
            ctx.fillRect(-1.75, -c + 0.5, 3.5, 4)
            ctx.restore()
        }
        ctx.lineWidth = 2.2
        ctx.beginPath()
        ctx.arc(0, 0, c * 0.58, 0, 2 * Math.PI)
        ctx.stroke()
        ctx.lineWidth = 1.8
        ctx.beginPath()
        ctx.arc(0, 0, c * 0.24, 0, 2 * Math.PI)
        ctx.stroke()
    }
}
