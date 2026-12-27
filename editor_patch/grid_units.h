#pragma once

// The top bar Grid list in the units Alpine Preferences picks (Classic or Metric), typed grid sizes, snapping to the
// grid, and the grid lines the views draw

// value rounded to the nearest multiple of grid: in Classic as stock's float rounding, in Metric to the float nearest
// the decimal multiple
float grid_units_round(float value, float grid);

// Decimals that show a multiple of grid exactly, from 2 to 7
int grid_units_decimals(float grid);

// After the Grid units preference changed: the nearest size of the new list
void grid_units_changed();
// Preferences Cancel: the grid size the dialog opened with
void grid_units_restore(float grid_size);

// A size is being typed in the top bar's Grid list
bool grid_units_typing();

void ApplyGridUnitsPatches();
