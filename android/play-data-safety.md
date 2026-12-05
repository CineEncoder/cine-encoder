# Google Play Data safety for Cine Encoder

For the current Android build, answer **No** to whether the app collects or
shares any required user data types. Selected media, file metadata and queue
records are processed locally. Sharing an export is an explicit user action
through the Android chooser. It falls under Google's exception for expected,
user-initiated sharing.

The app has no account creation. If asked, answer **No**. Complete only the
fields applicable to the answers above. Recheck the merged production manifest
and dependencies if the release adds analytics, ads, networking or new SDKs.

Publish `privacy-policy.html` at a public HTTPS address accessible without
sign-in. In Play Console open **Policy and programs → App content** and submit
the privacy-policy URL and Data safety form. The in-app policy is under About.

[Google Play Data safety definitions](https://support.google.com/googleplay/android-developer/answer/10787469)
