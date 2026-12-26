//! DPAPI (Data Protection API) wrapper for Windows.
//!
//! Provides encryption and decryption of secrets (server configs, credentials, subscriptions)
//! tied to the current Windows user profile, with app-specific entropy to prevent
//! cross-purpose decryption.

use crate::error::WindowsError;
use sha2::{Digest, Sha256};
use windows::core::PWSTR;
use windows::Win32::Foundation::LocalFree;
use windows::Win32::Security::Cryptography::{
    CryptProtectData, CryptUnprotectData, CRYPTPROTECT_UI_FORBIDDEN, CRYPT_INTEGER_BLOB,
};

fn derive_entropy(purpose: &str) -> Vec<u8> {
    let mut hasher = Sha256::new();
    let label = format!("BusterVPN.{}.v1", purpose);
    hasher.update(label.as_bytes());
    hasher.finalize().to_vec()
}

/// Encrypts bytes using Windows DPAPI (CurrentUser) with entropy derived from `purpose`.
pub fn protect(plaintext: &[u8], purpose: &str) -> Result<Vec<u8>, WindowsError> {
    if plaintext.is_empty() {
        return Err(WindowsError::Win32(windows::core::Error::new(
            windows::core::HRESULT(-1),
            "DPAPI input is empty",
        )));
    }

    let entropy = derive_entropy(purpose);

    let in_blob = CRYPT_INTEGER_BLOB {
        cbData: plaintext.len().try_into().map_err(|_| {
            std::io::Error::new(std::io::ErrorKind::InvalidInput, "DPAPI input too large")
        })?,
        pbData: plaintext.as_ptr() as *mut u8,
    };

    let entropy_blob = CRYPT_INTEGER_BLOB {
        cbData: entropy.len() as u32,
        pbData: entropy.as_ptr() as *mut u8,
    };

    let mut out_blob = CRYPT_INTEGER_BLOB::default();

    // SAFETY: Both input buffers and the writable output blob live through this call.
    unsafe {
        CryptProtectData(
            &in_blob,
            PWSTR::null(),
            Some(&entropy_blob),
            None,
            None,
            CRYPTPROTECT_UI_FORBIDDEN,
            &mut out_blob,
        )?;
    }
    // SAFETY: Successful DPAPI call transferred ownership of its output to us.
    unsafe { copy_output(out_blob) }
}

/// Decrypts DPAPI-encrypted ciphertext with entropy derived from `purpose`.
pub fn unprotect(ciphertext: &[u8], purpose: &str) -> Result<Vec<u8>, WindowsError> {
    if ciphertext.is_empty() {
        return Err(WindowsError::Win32(windows::core::Error::new(
            windows::core::HRESULT(-1),
            "DPAPI ciphertext is empty",
        )));
    }

    let entropy = derive_entropy(purpose);

    let in_blob = CRYPT_INTEGER_BLOB {
        cbData: ciphertext.len().try_into().map_err(|_| {
            std::io::Error::new(std::io::ErrorKind::InvalidInput, "DPAPI input too large")
        })?,
        pbData: ciphertext.as_ptr() as *mut u8,
    };

    let entropy_blob = CRYPT_INTEGER_BLOB {
        cbData: entropy.len() as u32,
        pbData: entropy.as_ptr() as *mut u8,
    };

    let mut out_blob = CRYPT_INTEGER_BLOB::default();

    // SAFETY: Both input buffers and the writable output blob live through this call.
    unsafe {
        CryptUnprotectData(
            &in_blob,
            None,
            Some(&entropy_blob),
            None,
            None,
            CRYPTPROTECT_UI_FORBIDDEN,
            &mut out_blob,
        )?;
    }
    // SAFETY: Successful DPAPI call transferred ownership of its output to us.
    unsafe { copy_output(out_blob) }
}

/// # Safety
/// The blob must be the owned output of a successful DPAPI call.
unsafe fn copy_output(blob: CRYPT_INTEGER_BLOB) -> Result<Vec<u8>, WindowsError> {
    if blob.pbData.is_null() {
        return Err(WindowsError::Win32(windows::core::Error::new(
            windows::core::HRESULT(-1),
            "DPAPI returned no output",
        )));
    }
    // SAFETY: DPAPI returned a readable allocation of cbData bytes, still owned here.
    let bytes = unsafe { std::slice::from_raw_parts(blob.pbData, blob.cbData as usize) }.to_vec();
    // SAFETY: This DPAPI allocation is released exactly once, after copying.
    unsafe {
        let _ = LocalFree(windows::Win32::Foundation::HLOCAL(blob.pbData as _));
    }
    if bytes.is_empty() {
        return Err(WindowsError::Win32(windows::core::Error::new(
            windows::core::HRESULT(-1),
            "DPAPI returned empty output",
        )));
    }
    Ok(bytes)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_dpapi_roundtrip() {
        let secret = b"super_secret_vpn_private_key_or_password";
        let purpose = "ProfileStore";

        let encrypted = protect(secret, purpose).expect("encryption failed");
        assert_ne!(encrypted, secret);

        let decrypted = unprotect(&encrypted, purpose).expect("decryption failed");
        assert_eq!(decrypted, secret);
    }

    #[test]
    fn test_dpapi_wrong_purpose_fails() {
        let secret = b"test_secret";
        let encrypted = protect(secret, "PurposeA").expect("encryption failed");

        // Decrypting with wrong purpose must fail
        let result = unprotect(&encrypted, "PurposeB");
        assert!(result.is_err());
    }
}
