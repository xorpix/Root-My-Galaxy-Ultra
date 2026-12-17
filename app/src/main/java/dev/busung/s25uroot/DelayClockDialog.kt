package dev.busung.s25uroot

import android.view.HapticFeedbackConstants
import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.spring
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.drag
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.window.Dialog
import kotlin.math.atan2
import kotlin.math.cos
import kotlin.math.roundToInt
import kotlin.math.sin

private enum class DelayHand { Minutes, Seconds }

/**
 * Which mark on a clock face a touch lands on.
 *
 * Zero is straight up, and the face runs clockwise, the same way a minute hand moves.
 * Sixty marks around the circle, so any whole minute or second is one mark.
 */
internal fun clockUnit(dx: Float, dy: Float): Int {
    val degrees = Math.toDegrees(atan2(dy.toDouble(), dx.toDouble())) + 90.0
    val wrapped = ((degrees % 360.0) + 360.0) % 360.0
    return ((wrapped / 360.0) * 60.0).roundToInt() % 60
}

/**
 * A clock for the root-on-boot delay.
 *
 * Minutes and seconds are each a full turn of the same face, so the wait can be any
 * whole second up to 59:59. Nothing here is typed.
 */
@Composable
internal fun DelayClockDialog(
    seconds: Int,
    onDismiss: () -> Unit,
    onConfirm: (Int) -> Unit,
) {
    val initial = BootSettle.clampAutoDelay(seconds)
    var minutes by remember(initial) { mutableStateOf(initial / 60) }
    var secs by remember(initial) { mutableStateOf(initial % 60) }
    val picked = remember(initial) { intArrayOf(initial / 60, initial % 60) }
    var hand by remember { mutableStateOf(if (initial >= 60) DelayHand.Minutes else DelayHand.Seconds) }
    var dragging by remember { mutableStateOf(false) }
    val view = LocalView.current
    val scheme = MaterialTheme.colorScheme

    Dialog(onDismissRequest = onDismiss) {
        Surface(
            modifier = Modifier.widthIn(max = 400.dp).fillMaxWidth(),
            shape = RoundedCornerShape(28.dp),
            color = scheme.surfaceContainerHigh,
        ) {
            Column(
                modifier = Modifier.padding(start = 20.dp, end = 20.dp, top = 22.dp, bottom = 12.dp),
                horizontalAlignment = Alignment.CenterHorizontally,
            ) {
                Text(
                    text = stringResource(R.string.settings_autoroot_settle),
                    style = MaterialTheme.typography.titleLarge,
                    modifier = Modifier.fillMaxWidth(),
                )
                Text(
                    text = BootSettle.label(minutes * 60 + secs),
                    style = MaterialTheme.typography.bodyMedium,
                    color = scheme.onSurfaceVariant,
                    modifier = Modifier.fillMaxWidth().padding(top = 2.dp, bottom = 16.dp),
                )
                Row(horizontalArrangement = Arrangement.spacedBy(10.dp), verticalAlignment = Alignment.CenterVertically) {
                    DelayDigit(
                        value = minutes,
                        caption = stringResource(R.string.delay_clock_minutes),
                        selected = hand == DelayHand.Minutes,
                        onClick = { hand = DelayHand.Minutes },
                    )
                    Text(
                        text = ":",
                        style = MaterialTheme.typography.displaySmall,
                        color = scheme.onSurfaceVariant,
                        modifier = Modifier.padding(bottom = 18.dp),
                    )
                    DelayDigit(
                        value = secs,
                        caption = stringResource(R.string.delay_clock_seconds),
                        selected = hand == DelayHand.Seconds,
                        onClick = { hand = DelayHand.Seconds },
                    )
                }
                DelayFace(
                    unit = if (hand == DelayHand.Minutes) minutes else secs,
                    dragging = dragging,
                    handColor = scheme.primary,
                    trackColor = scheme.surfaceVariant,
                    tickColor = scheme.onSurfaceVariant,
                    onDrag = { dragging = it },
                    onUnit = { unit ->
                        val next = ((unit % 60) + 60) % 60
                        val index = if (hand == DelayHand.Minutes) 0 else 1
                        if (picked[index] == next) return@DelayFace
                        picked[index] = next
                        if (index == 0) minutes = next else secs = next
                        view.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK)
                    },
                    modifier = Modifier.padding(top = 8.dp, bottom = 4.dp),
                )
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    TextButton(onClick = {
                        minutes = 0
                        secs = 0
                        picked[0] = 0
                        picked[1] = 0
                    }) {
                        Text(stringResource(R.string.delay_clock_off))
                    }
                    Box(Modifier.weight(1f))
                    TextButton(onClick = onDismiss) { Text(stringResource(R.string.action_cancel)) }
                    TextButton(onClick = { onConfirm(BootSettle.clampAutoDelay(minutes * 60 + secs)) }) {
                        Text(stringResource(R.string.action_save))
                    }
                }
            }
        }
    }
}

@Composable
private fun DelayDigit(value: Int, caption: String, selected: Boolean, onClick: () -> Unit) {
    val scheme = MaterialTheme.colorScheme
    val background = if (selected) scheme.primaryContainer else Color.Transparent
    val content = if (selected) scheme.onPrimaryContainer else scheme.onSurface
    Column(horizontalAlignment = Alignment.CenterHorizontally) {
        Text(
            text = "%02d".format(value),
            color = content,
            fontWeight = FontWeight.Medium,
            textAlign = TextAlign.Center,
            style = MaterialTheme.typography.displaySmall.copy(fontFeatureSettings = "tnum"),
            modifier = Modifier
                .clip(RoundedCornerShape(16.dp))
                .background(background)
                .clickable(onClick = onClick)
                .padding(horizontal = 16.dp, vertical = 6.dp),
        )
        Text(
            text = caption,
            style = MaterialTheme.typography.labelMedium,
            color = if (selected) scheme.primary else scheme.onSurfaceVariant,
            modifier = Modifier.padding(top = 4.dp),
        )
    }
}

@Composable
private fun DelayFace(
    unit: Int,
    dragging: Boolean,
    handColor: Color,
    trackColor: Color,
    tickColor: Color,
    onDrag: (Boolean) -> Unit,
    onUnit: (Int) -> Unit,
    modifier: Modifier = Modifier,
) {
    val latest = rememberUpdatedState(onUnit)
    val animated by animateFloatAsState(
        targetValue = unit.toFloat(),
        animationSpec = spring(stiffness = Spring.StiffnessMediumLow),
        label = "delay-hand",
    )
    val shown = if (dragging) unit.toFloat() else animated
    Box(
        modifier = modifier.size(268.dp).pointerInput(Unit) {
            awaitEachGesture {
                val down = awaitFirstDown()
                onDrag(true)
                latest.value(down.position.clockUnit(size.width, size.height))
                drag(down.id) { change ->
                    change.consume()
                    latest.value(change.position.clockUnit(size.width, size.height))
                }
                onDrag(false)
            }
        },
    ) {
        Canvas(Modifier.fillMaxSize()) {
            val radius = size.minDimension / 2f
            val center = Offset(size.width / 2f, size.height / 2f)
            val stroke = 14.dp.toPx()
            drawCircle(color = trackColor, radius = radius - stroke, center = center)
            drawArc(
                color = trackColor,
                startAngle = -90f,
                sweepAngle = 360f,
                useCenter = false,
                topLeft = Offset(center.x - radius + stroke / 2f, center.y - radius + stroke / 2f),
                size = Size((radius - stroke / 2f) * 2f, (radius - stroke / 2f) * 2f),
                style = Stroke(width = stroke, cap = StrokeCap.Round),
            )
            val sweep = shown / 60f * 360f
            if (sweep > 0.4f) {
                drawArc(
                    color = handColor,
                    startAngle = -90f,
                    sweepAngle = sweep,
                    useCenter = false,
                    topLeft = Offset(center.x - radius + stroke / 2f, center.y - radius + stroke / 2f),
                    size = Size((radius - stroke / 2f) * 2f, (radius - stroke / 2f) * 2f),
                    style = Stroke(width = stroke, cap = StrokeCap.Round),
                )
            }
            for (mark in 0 until 60) {
                val angle = Math.toRadians(mark * 6.0 - 90.0)
                val outer = radius - stroke - 8.dp.toPx()
                val inner = outer - if (mark % 5 == 0) 12.dp.toPx() else 6.dp.toPx()
                drawLine(
                    color = if (mark % 5 == 0) tickColor else tickColor.copy(alpha = 0.45f),
                    start = Offset(center.x + cos(angle).toFloat() * inner, center.y + sin(angle).toFloat() * inner),
                    end = Offset(center.x + cos(angle).toFloat() * outer, center.y + sin(angle).toFloat() * outer),
                    strokeWidth = if (mark % 5 == 0) 2.4.dp.toPx() else 1.4.dp.toPx(),
                    cap = StrokeCap.Round,
                )
            }
            val handAngle = Math.toRadians(shown * 6.0 - 90.0)
            val tip = Offset(
                center.x + cos(handAngle).toFloat() * (radius - stroke - 28.dp.toPx()),
                center.y + sin(handAngle).toFloat() * (radius - stroke - 28.dp.toPx()),
            )
            drawLine(handColor, center, tip, strokeWidth = 3.dp.toPx(), cap = StrokeCap.Round)
            drawCircle(handColor, radius = 5.dp.toPx(), center = center)
            drawCircle(handColor, radius = 14.dp.toPx(), center = tip)
            drawCircle(Color.White, radius = 5.dp.toPx(), center = tip)
        }
        for (mark in 0 until 12) {
            val value = mark * 5
            val angle = Math.toRadians(value * 6.0 - 90.0)
            Text(
                text = value.toString(),
                style = MaterialTheme.typography.labelMedium,
                color = if (value == unit) handColor else tickColor,
                fontWeight = if (value == unit) FontWeight.Bold else FontWeight.Normal,
                modifier = Modifier.align(Alignment.Center).offsetClock(angle, 76.dp),
            )
        }
    }
}

private fun Modifier.offsetClock(angle: Double, reach: Dp): Modifier = this.then(
    Modifier.offset {
        val px = reach.toPx()
        IntOffset((cos(angle) * px).roundToInt(), (sin(angle) * px).roundToInt())
    },
)

private fun Offset.clockUnit(width: Int, height: Int): Int =
    clockUnit(x - width / 2f, y - height / 2f)
