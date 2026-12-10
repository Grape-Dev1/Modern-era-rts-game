# Map data sources

## fulda_gap.rtsmap

Elevation from the **Terrain Tiles** open dataset on AWS (Mapzen / Linux Foundation), "terrarium"
encoding, read at zoom 13 and resampled to a 640 x 640 cell grid (4 m cells, 2.56 km square)
centred on 50.67 N, 9.77 E by `tools/terrain/import_heightmap.py`. Heights shifted so the lowest
point is 3 m above the game's sea level.

The dataset combines several public sources. For this area the main one is:

- SRTM, courtesy of the U.S. Geological Survey (public domain).

Other sources in the dataset, with their required notices, are listed at
https://github.com/tilezen/joerd/blob/master/docs/attribution.md . The in-game credits will carry
"Elevation data: Terrain Tiles (Mapzen / AWS Open Data), SRTM courtesy of the U.S. Geological Survey"
plus any notice that list requires for the tiles used.

Place, nation and unit names in the game are fictional; only the terrain shape is real.
