//! User-interactive authentication: which way to answer the homeserver.

const PASSWORD_STAGE: &str = "m.login.password";

#[derive(Debug, PartialEq, Eq)]
pub(super) enum UiaMethod {
    /// Ask for the password and send it.
    Password,
    /// Open the homeserver's fallback page for this stage.
    Fallback(String),
}

/// `flows` are the offered flows, each a list of stage names. There is no
/// fallback page for the password stage, so a password-only flow wins.
pub(super) fn method(flows: &[Vec<&str>]) -> UiaMethod {
    if flows.iter().any(|f| f.as_slice() == [PASSWORD_STAGE]) {
        return UiaMethod::Password;
    }
    let stage = flows.first().and_then(|f| f.first()).copied();
    UiaMethod::Fallback(stage.unwrap_or_default().to_owned())
}

/// [`method`] for a homeserver's UIA response.
pub(super) fn method_for(info: &matrix_sdk::ruma::api::client::uiaa::UiaaInfo) -> UiaMethod {
    let flows: Vec<Vec<&str>> = info
        .flows
        .iter()
        .map(|f| f.stages.iter().map(|s| s.as_str()).collect())
        .collect();
    method(&flows)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_password_flow_is_preferred_and_other_stages_use_the_fallback_page() {
        let password = UiaMethod::Password;
        assert_eq!(method(&[vec!["m.login.password"]]), password);
        assert_eq!(
            method(&[vec!["m.login.sso"], vec!["m.login.password"]]),
            password
        );
        assert_eq!(
            method(&[vec!["m.login.sso"]]),
            UiaMethod::Fallback("m.login.sso".to_owned())
        );
        // A password alone doesn't complete a two-stage flow.
        assert_eq!(
            method(&[vec!["m.login.terms", "m.login.password"]]),
            UiaMethod::Fallback("m.login.terms".to_owned())
        );
        assert_eq!(method(&[]), UiaMethod::Fallback(String::new()));
    }
}
