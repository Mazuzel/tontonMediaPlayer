# Tonton Stage Mapper

## Download non standard addons
- https://github.com/kylemcdonald/ofxCv (/!\ addon is clearly not supported anymore)
- https://github.com/danomatika/ofxMidi
- https://github.com/Mazuzel/ofxTensorFlow2 (forked from zkmkarlsruhe/ofxTensorFlow2 on July 2024)

## Important steps with ofxTensorFlow BEFORE creating the project
Read carefuly the documentation and the steps to download tensorflow lib + include files.
Without those files on the disk, project will encounter link error.

## Creating the project on MacOS

Open OF/projectGenerator/projectGenerator.app
Configure the following addons:
- ofxCv
- ofxGui
- ofxMidi
- ofxOpenCV
- ofxTensorFlow2
- ofxXmlSettings
Create the project

Then follow ofxTensorFlow2 guidelines to add a script into the project that will embed tensorflow dylib files.

Open the project with xcode. It is necessary to disable signing for embedded tensorflow libraries. Otherwise, Apple won't allow building the project using dylib files.
Reason: As of macOS 10.10.4, for security reasons, you are not allowed to use a dylib outside the directories that Apple deems as secure as
![Disabling signing for tensorflow dylib](doc/tensorflow_disable_sign.jpg)
