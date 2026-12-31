//! Free cells of a page. The server checks each place again.
// SPDX-License-Identifier: AGPL-3.0-or-later

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) struct Area {
    pub(crate) at: (u8, u8),
    pub(crate) size: (u8, u8),
}

impl Area {
    /// An item without a size fits no grid, but where it lies nothing else can.
    fn touches(&self, other: &Self) -> bool {
        let overlap = |a: u8, long: u8, b: u8, wide: u8| {
            u16::from(a) < u16::from(b) + u16::from(wide.max(1)) && u16::from(b) < u16::from(a) + u16::from(long.max(1))
        };
        overlap(self.at.0, self.size.0, other.at.0, other.size.0) && overlap(self.at.1, self.size.1, other.at.1, other.size.1)
    }
}

#[derive(Clone, Debug)]
pub(crate) struct Grid {
    size: (u8, u8),
    taken: Vec<Area>,
}

impl Grid {
    pub(crate) fn new(size: (u8, u8), taken: impl IntoIterator<Item = Area>) -> Self {
        Self { size, taken: taken.into_iter().collect() }
    }

    pub(crate) fn holds(&self, item: Area) -> bool {
        let ends = |at: u8, long: u8, room: u8| long > 0 && u16::from(at) + u16::from(long) <= u16::from(room);
        ends(item.at.0, item.size.0, self.size.0) && ends(item.at.1, item.size.1, self.size.1)
    }

    pub(crate) fn fits(&self, item: Area) -> bool {
        self.holds(item) && !self.taken.iter().any(|other| other.touches(&item))
    }

    /// Column by column, as the offline stash looks for a place.
    pub(crate) fn first(&self, size: (u8, u8)) -> Option<(u8, u8)> {
        let (columns, rows) = self.size;
        (0..columns).flat_map(|x| (0..rows).map(move |y| (x, y))).find(|&at| self.fits(Area { at, size }))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn an_item_without_a_size_never_fits_and_blocks_its_cell() {
        let empty = Grid::new((10, 6), []);
        for size in [(0, 0), (0, 1), (1, 0)] {
            assert_eq!(empty.first(size), None);
            let grid = Grid::new((10, 6), [Area { at: (0, 0), size }]);
            assert_eq!(grid.first((1, 1)), Some((0, 1)));
        }
    }

    #[test]
    fn borders_and_neighbours_count() {
        let grid = Grid::new((10, 6), [Area { at: (0, 0), size: (2, 3) }]);
        assert_eq!(grid.first((1, 1)), Some((0, 3)));
        assert_eq!(grid.first((2, 4)), Some((2, 0)));
        assert!(!grid.fits(Area { at: (9, 5), size: (2, 1) }) && !grid.fits(Area { at: (255, 255), size: (255, 255) }));
        assert!(grid.fits(Area { at: (9, 5), size: (1, 1) }) && !grid.fits(Area { at: (1, 2), size: (1, 1) }));
    }
}
