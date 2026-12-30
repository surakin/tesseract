//! What is published under one name, when publishing takes a network round
//! trip and may be cancelled while it runs.

pub(super) struct PublishSlot<T>(std::sync::Mutex<(u64, Option<T>)>);

impl<T> Default for PublishSlot<T> {
    fn default() -> Self {
        Self(std::sync::Mutex::new((0, None)))
    }
}

impl<T> PublishSlot<T> {
    fn lock(&self) -> std::sync::MutexGuard<'_, (u64, Option<T>)> {
        self.0.lock().unwrap_or_else(|e| e.into_inner())
    }

    /// Taken before publishing, and handed back to [`Self::fill`].
    pub fn ticket(&self) -> u64 {
        self.lock().0
    }

    /// Stores what was published, or hands it back if [`Self::clear`] ran
    /// since `ticket` was taken: it then has to be unpublished. So does a
    /// displaced earlier value, returned on success.
    pub fn fill(&self, ticket: u64, value: T) -> Result<Option<T>, T> {
        let mut slot = self.lock();
        if slot.0 != ticket {
            return Err(value);
        }
        Ok(slot.1.replace(value))
    }

    /// Empties the slot and voids every ticket taken so far.
    pub fn clear(&self) -> Option<T> {
        let mut slot = self.lock();
        slot.0 += 1;
        slot.1.take()
    }

    pub fn with<R>(&self, f: impl FnOnce(Option<&T>) -> R) -> R {
        f(self.lock().1.as_ref())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_publish_cancelled_while_running_is_handed_back() {
        let slot = PublishSlot::<u8>::default();
        let ticket = slot.ticket();
        assert_eq!(slot.clear(), None);
        assert_eq!(slot.fill(ticket, 1), Err(1));
        assert_eq!(slot.with(|v| v.copied()), None);

        assert_eq!(slot.fill(slot.ticket(), 2), Ok(None));
        // A second publish under the same name displaces the first.
        assert_eq!(slot.fill(slot.ticket(), 3), Ok(Some(2)));
        assert_eq!(slot.with(|v| v.copied()), Some(3));
        assert_eq!(slot.clear(), Some(3));
    }
}
