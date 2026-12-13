//! Samples préchargés en mémoire.

use alloc::vec::Vec;

/// Un sample déjà rééchantillonné à la fréquence du moteur.
#[derive(Clone, Debug, PartialEq)]
pub struct Sample {
    channels: u8,
    /// Données entrelacées.
    data: Vec<f32>,
}

impl Sample {
    /// `channels` : 1 (mono) ou 2 (stéréo entrelacé).
    pub fn new(channels: u8, data: Vec<f32>) -> Self {
        assert!(channels == 1 || channels == 2, "{channels} canaux");
        Self { channels, data }
    }

    pub fn channels(&self) -> u8 {
        self.channels
    }

    /// Données entrelacées.
    pub fn data(&self) -> &[f32] {
        &self.data
    }

    pub fn frames(&self) -> usize {
        self.data.len() / self.channels as usize
    }

    /// Trame `i` en stéréo. `i` doit être < [`Sample::frames`].
    #[inline]
    pub fn frame(&self, i: usize) -> (f32, f32) {
        if self.channels == 1 {
            let v = self.data[i];
            (v, v)
        } else {
            (self.data[2 * i], self.data[2 * i + 1])
        }
    }
}

/// Tous les samples du set, chargés avant de jouer.
#[derive(Clone, Debug, Default)]
pub struct SampleBank {
    samples: Vec<Sample>,
}

impl SampleBank {
    pub fn add(&mut self, sample: Sample) -> usize {
        self.samples.push(sample);
        self.samples.len() - 1
    }

    /// Prévoit la place de `additional` samples de plus, pour que
    /// [`SampleBank::add_in_place`] n'alloue pas.
    pub fn reserve(&mut self, additional: usize) {
        self.samples.reserve_exact(additional);
    }

    /// Ajoute sans jamais allouer (utilisable dans le callback) ; `None` si
    /// la place réservée est pleine.
    pub fn add_in_place(&mut self, sample: Sample) -> Option<usize> {
        if self.samples.len() == self.samples.capacity() {
            return None;
        }
        Some(self.add(sample))
    }

    pub fn get(&self, index: usize) -> Option<&Sample> {
        self.samples.get(index)
    }

    pub fn len(&self) -> usize {
        self.samples.len()
    }

    pub fn is_empty(&self) -> bool {
        self.samples.is_empty()
    }
}
