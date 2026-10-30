package cn.fbox.console.ui

import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Shapes
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.unit.dp

/** Shared warm colors from the original device Web console; hardware colors stay unchanged. */
@Composable
fun FboxTheme(content: @Composable () -> Unit) {
    MaterialTheme(
        colorScheme = lightColorScheme(
            primary = Color(0xFFD97706), onPrimary = Color.White,
            primaryContainer = Color(0xFFF6E9D4), onPrimaryContainer = Color(0xFF75420D),
            secondary = Color(0xFFB45309), secondaryContainer = Color(0xFFF3EDE2),
            background = Color(0xFFFAF7F1), onBackground = Color(0xFF3B3025),
            surface = Color(0xFFFFFDF9), onSurface = Color(0xFF3B3025),
            surfaceVariant = Color(0xFFF3EDE2), onSurfaceVariant = Color(0xFF8A7D6B),
            outline = Color(0xFFD6C5A9), outlineVariant = Color(0xFFECE4D3),
        ),
        shapes = Shapes(
            extraSmall = RoundedCornerShape(18.dp), small = RoundedCornerShape(20.dp),
            medium = RoundedCornerShape(24.dp), large = RoundedCornerShape(28.dp),
            extraLarge = RoundedCornerShape(32.dp),
        ),
        content = content,
    )
}
