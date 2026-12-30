---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Interop](index.md)

# NativeFunction
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Interop`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Index of every entry in the table (and in NativeApi).</p>

## Syntax

```csharp
public enum NativeFunction
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-logwrite"><td><code>LogWrite</code></td><td><code>0</code></td><td><p>The write function of the log group.</p></td></tr>
<tr id="member-scriptregisterclass"><td><code>ScriptRegisterClass</code></td><td><code>1</code></td><td><p>The register class function of the script group.</p></td></tr>
<tr id="member-scriptregisterfield"><td><code>ScriptRegisterField</code></td><td><code>2</code></td><td><p>The register field function of the script group.</p></td></tr>
<tr id="member-scriptmarkfaulted"><td><code>ScriptMarkFaulted</code></td><td><code>3</code></td><td><p>The mark faulted function of the script group.</p></td></tr>
<tr id="member-scriptadd"><td><code>ScriptAdd</code></td><td><code>4</code></td><td><p>The add function of the script group.</p></td></tr>
<tr id="member-scriptgetslots"><td><code>ScriptGetSlots</code></td><td><code>5</code></td><td><p>The get slots function of the script group.</p></td></tr>
<tr id="member-entitycreate"><td><code>EntityCreate</code></td><td><code>6</code></td><td><p>The create function of the entity group.</p></td></tr>
<tr id="member-entitydestroy"><td><code>EntityDestroy</code></td><td><code>7</code></td><td><p>The destroy function of the entity group.</p></td></tr>
<tr id="member-entityisalive"><td><code>EntityIsAlive</code></td><td><code>8</code></td><td><p>The is alive function of the entity group.</p></td></tr>
<tr id="member-entitygetname"><td><code>EntityGetName</code></td><td><code>9</code></td><td><p>The get name function of the entity group.</p></td></tr>
<tr id="member-entityfindbyname"><td><code>EntityFindByName</code></td><td><code>10</code></td><td><p>The find by name function of the entity group.</p></td></tr>
<tr id="member-componentlookuptype"><td><code>ComponentLookupType</code></td><td><code>11</code></td><td><p>The lookup type function of the component group.</p></td></tr>
<tr id="member-componentregistermanaged"><td><code>ComponentRegisterManaged</code></td><td><code>12</code></td><td><p>The register managed function of the component group.</p></td></tr>
<tr id="member-componenthas"><td><code>ComponentHas</code></td><td><code>13</code></td><td><p>The has function of the component group.</p></td></tr>
<tr id="member-componentadd"><td><code>ComponentAdd</code></td><td><code>14</code></td><td><p>The add function of the component group.</p></td></tr>
<tr id="member-componentremove"><td><code>ComponentRemove</code></td><td><code>15</code></td><td><p>The remove function of the component group.</p></td></tr>
<tr id="member-componentget"><td><code>ComponentGet</code></td><td><code>16</code></td><td><p>The get function of the component group.</p></td></tr>
<tr id="member-componentset"><td><code>ComponentSet</code></td><td><code>17</code></td><td><p>The set function of the component group.</p></td></tr>
<tr id="member-componentsetenabled"><td><code>ComponentSetEnabled</code></td><td><code>18</code></td><td><p>The set enabled function of the component group.</p></td></tr>
<tr id="member-componentisenabled"><td><code>ComponentIsEnabled</code></td><td><code>19</code></td><td><p>The is enabled function of the component group.</p></td></tr>
<tr id="member-scriptsetenabled"><td><code>ScriptSetEnabled</code></td><td><code>20</code></td><td><p>The set enabled function of the script group.</p></td></tr>
<tr id="member-scriptisenabled"><td><code>ScriptIsEnabled</code></td><td><code>21</code></td><td><p>The is enabled function of the script group.</p></td></tr>
<tr id="member-querybegin"><td><code>QueryBegin</code></td><td><code>22</code></td><td><p>The begin function of the query group.</p></td></tr>
<tr id="member-querybeginaccess"><td><code>QueryBeginAccess</code></td><td><code>23</code></td><td><p>The begin access function of the query group.</p></td></tr>
<tr id="member-queryend"><td><code>QueryEnd</code></td><td><code>24</code></td><td><p>The end function of the query group.</p></td></tr>
<tr id="member-transformgetlocal"><td><code>TransformGetLocal</code></td><td><code>25</code></td><td><p>The get local function of the transform group.</p></td></tr>
<tr id="member-transformsetlocal"><td><code>TransformSetLocal</code></td><td><code>26</code></td><td><p>The set local function of the transform group.</p></td></tr>
<tr id="member-transformgetworldmatrix"><td><code>TransformGetWorldMatrix</code></td><td><code>27</code></td><td><p>The get world matrix function of the transform group.</p></td></tr>
<tr id="member-transformgetworld"><td><code>TransformGetWorld</code></td><td><code>28</code></td><td><p>The get world function of the transform group.</p></td></tr>
<tr id="member-transformsetworld"><td><code>TransformSetWorld</code></td><td><code>29</code></td><td><p>The set world function of the transform group.</p></td></tr>
<tr id="member-transformsetparentex"><td><code>TransformSetParentEx</code></td><td><code>30</code></td><td><p>The set parent ex function of the transform group.</p></td></tr>
<tr id="member-transformgetinterpolated"><td><code>TransformGetInterpolated</code></td><td><code>31</code></td><td><p>The get interpolated function of the transform group.</p></td></tr>
<tr id="member-entitysetname"><td><code>EntitySetName</code></td><td><code>32</code></td><td><p>The set name function of the entity group.</p></td></tr>
<tr id="member-entitygetparent"><td><code>EntityGetParent</code></td><td><code>33</code></td><td><p>The get parent function of the entity group.</p></td></tr>
<tr id="member-entitygetroot"><td><code>EntityGetRoot</code></td><td><code>34</code></td><td><p>The get root function of the entity group.</p></td></tr>
<tr id="member-entitygetchildren"><td><code>EntityGetChildren</code></td><td><code>35</code></td><td><p>The get children function of the entity group.</p></td></tr>
<tr id="member-entitysetenabled"><td><code>EntitySetEnabled</code></td><td><code>36</code></td><td><p>The set enabled function of the entity group.</p></td></tr>
<tr id="member-entityisenabled"><td><code>EntityIsEnabled</code></td><td><code>37</code></td><td><p>The is enabled function of the entity group.</p></td></tr>
<tr id="member-entitygettag"><td><code>EntityGetTag</code></td><td><code>38</code></td><td><p>The get tag function of the entity group.</p></td></tr>
<tr id="member-entitysettag"><td><code>EntitySetTag</code></td><td><code>39</code></td><td><p>The set tag function of the entity group.</p></td></tr>
<tr id="member-entitygetlayer"><td><code>EntityGetLayer</code></td><td><code>40</code></td><td><p>The get layer function of the entity group.</p></td></tr>
<tr id="member-entitysetlayer"><td><code>EntitySetLayer</code></td><td><code>41</code></td><td><p>The set layer function of the entity group.</p></td></tr>
<tr id="member-entitygetguid"><td><code>EntityGetGuid</code></td><td><code>42</code></td><td><p>The get guid function of the entity group.</p></td></tr>
<tr id="member-entityfindbyguid"><td><code>EntityFindByGuid</code></td><td><code>43</code></td><td><p>The find by guid function of the entity group.</p></td></tr>
<tr id="member-entityfindbytag"><td><code>EntityFindByTag</code></td><td><code>44</code></td><td><p>The find by tag function of the entity group.</p></td></tr>
<tr id="member-entityfindbylayer"><td><code>EntityFindByLayer</code></td><td><code>45</code></td><td><p>The find by layer function of the entity group.</p></td></tr>
<tr id="member-entityduplicate"><td><code>EntityDuplicate</code></td><td><code>46</code></td><td><p>The duplicate function of the entity group.</p></td></tr>
<tr id="member-entitycreatemany"><td><code>EntityCreateMany</code></td><td><code>47</code></td><td><p>The create many function of the entity group.</p></td></tr>
<tr id="member-scenerequestload"><td><code>SceneRequestLoad</code></td><td><code>48</code></td><td><p>The request load function of the scene group.</p></td></tr>
<tr id="member-scenerequestloadasset"><td><code>SceneRequestLoadAsset</code></td><td><code>49</code></td><td><p>The request load asset function of the scene group.</p></td></tr>
<tr id="member-scenerequestunload"><td><code>SceneRequestUnload</code></td><td><code>50</code></td><td><p>The request unload function of the scene group.</p></td></tr>
<tr id="member-sceneisloaded"><td><code>SceneIsLoaded</code></td><td><code>51</code></td><td><p>The is loaded function of the scene group.</p></td></tr>
<tr id="member-sceneisloadpending"><td><code>SceneIsLoadPending</code></td><td><code>52</code></td><td><p>The is load pending function of the scene group.</p></td></tr>
<tr id="member-sceneactivepath"><td><code>SceneActivePath</code></td><td><code>53</code></td><td><p>The active path function of the scene group.</p></td></tr>
<tr id="member-sceneloadedcount"><td><code>SceneLoadedCount</code></td><td><code>54</code></td><td><p>The loaded count function of the scene group.</p></td></tr>
<tr id="member-sceneloadedpath"><td><code>SceneLoadedPath</code></td><td><code>55</code></td><td><p>The loaded path function of the scene group.</p></td></tr>
<tr id="member-sceneentitycount"><td><code>SceneEntityCount</code></td><td><code>56</code></td><td><p>The entity count function of the scene group.</p></td></tr>
<tr id="member-scenestructureversion"><td><code>SceneStructureVersion</code></td><td><code>57</code></td><td><p>The structure version function of the scene group.</p></td></tr>
<tr id="member-sceneroots"><td><code>SceneRoots</code></td><td><code>58</code></td><td><p>The roots function of the scene group.</p></td></tr>
<tr id="member-prefabinstantiate"><td><code>PrefabInstantiate</code></td><td><code>59</code></td><td><p>The instantiate function of the prefab group.</p></td></tr>
<tr id="member-prefabinstantiatemany"><td><code>PrefabInstantiateMany</code></td><td><code>60</code></td><td><p>The instantiate many function of the prefab group.</p></td></tr>
<tr id="member-prefabsourceof"><td><code>PrefabSourceOf</code></td><td><code>61</code></td><td><p>The source of function of the prefab group.</p></td></tr>
<tr id="member-prefabisinstanceroot"><td><code>PrefabIsInstanceRoot</code></td><td><code>62</code></td><td><p>The is instance root function of the prefab group.</p></td></tr>
<tr id="member-physicsraycast"><td><code>PhysicsRaycast</code></td><td><code>63</code></td><td><p>The raycast function of the physics group.</p></td></tr>
<tr id="member-physicsraycastall"><td><code>PhysicsRaycastAll</code></td><td><code>64</code></td><td><p>The raycast all function of the physics group.</p></td></tr>
<tr id="member-physicsshapecast"><td><code>PhysicsShapeCast</code></td><td><code>65</code></td><td><p>The shape cast function of the physics group.</p></td></tr>
<tr id="member-physicsoverlapsphere"><td><code>PhysicsOverlapSphere</code></td><td><code>66</code></td><td><p>The overlap sphere function of the physics group.</p></td></tr>
<tr id="member-physicsoverlapbox"><td><code>PhysicsOverlapBox</code></td><td><code>67</code></td><td><p>The overlap box function of the physics group.</p></td></tr>
<tr id="member-physicsgetlinearvelocity"><td><code>PhysicsGetLinearVelocity</code></td><td><code>68</code></td><td><p>The get linear velocity function of the physics group.</p></td></tr>
<tr id="member-physicssetlinearvelocity"><td><code>PhysicsSetLinearVelocity</code></td><td><code>69</code></td><td><p>The set linear velocity function of the physics group.</p></td></tr>
<tr id="member-physicsgetangularvelocity"><td><code>PhysicsGetAngularVelocity</code></td><td><code>70</code></td><td><p>The get angular velocity function of the physics group.</p></td></tr>
<tr id="member-physicssetangularvelocity"><td><code>PhysicsSetAngularVelocity</code></td><td><code>71</code></td><td><p>The set angular velocity function of the physics group.</p></td></tr>
<tr id="member-physicsaddforce"><td><code>PhysicsAddForce</code></td><td><code>72</code></td><td><p>The add force function of the physics group.</p></td></tr>
<tr id="member-physicsaddforceat"><td><code>PhysicsAddForceAt</code></td><td><code>73</code></td><td><p>The add force at function of the physics group.</p></td></tr>
<tr id="member-physicsaddtorque"><td><code>PhysicsAddTorque</code></td><td><code>74</code></td><td><p>The add torque function of the physics group.</p></td></tr>
<tr id="member-physicsmovekinematic"><td><code>PhysicsMoveKinematic</code></td><td><code>75</code></td><td><p>The move kinematic function of the physics group.</p></td></tr>
<tr id="member-physicsteleport"><td><code>PhysicsTeleport</code></td><td><code>76</code></td><td><p>The teleport function of the physics group.</p></td></tr>
<tr id="member-physicsissleeping"><td><code>PhysicsIsSleeping</code></td><td><code>77</code></td><td><p>The is sleeping function of the physics group.</p></td></tr>
<tr id="member-physicswake"><td><code>PhysicsWake</code></td><td><code>78</code></td><td><p>The wake function of the physics group.</p></td></tr>
<tr id="member-physicsgetgravity"><td><code>PhysicsGetGravity</code></td><td><code>79</code></td><td><p>The get gravity function of the physics group.</p></td></tr>
<tr id="member-physicssetgravity"><td><code>PhysicsSetGravity</code></td><td><code>80</code></td><td><p>The set gravity function of the physics group.</p></td></tr>
<tr id="member-physicslayerindex"><td><code>PhysicsLayerIndex</code></td><td><code>81</code></td><td><p>The layer index function of the physics group.</p></td></tr>
<tr id="member-physicslayername"><td><code>PhysicsLayerName</code></td><td><code>82</code></td><td><p>The layer name function of the physics group.</p></td></tr>
<tr id="member-physicslayerscollide"><td><code>PhysicsLayersCollide</code></td><td><code>83</code></td><td><p>The layers collide function of the physics group.</p></td></tr>
<tr id="member-physicscharactermove"><td><code>PhysicsCharacterMove</code></td><td><code>84</code></td><td><p>The character move function of the physics group.</p></td></tr>
<tr id="member-physicscharacterisgrounded"><td><code>PhysicsCharacterIsGrounded</code></td><td><code>85</code></td><td><p>The character is grounded function of the physics group.</p></td></tr>
<tr id="member-physicscharactervelocity"><td><code>PhysicsCharacterVelocity</code></td><td><code>86</code></td><td><p>The character velocity function of the physics group.</p></td></tr>
<tr id="member-audioplay"><td><code>AudioPlay</code></td><td><code>87</code></td><td><p>The play function of the audio group.</p></td></tr>
<tr id="member-audiostop"><td><code>AudioStop</code></td><td><code>88</code></td><td><p>The stop function of the audio group.</p></td></tr>
<tr id="member-audiopause"><td><code>AudioPause</code></td><td><code>89</code></td><td><p>The pause function of the audio group.</p></td></tr>
<tr id="member-audioresume"><td><code>AudioResume</code></td><td><code>90</code></td><td><p>The resume function of the audio group.</p></td></tr>
<tr id="member-audioisplaying"><td><code>AudioIsPlaying</code></td><td><code>91</code></td><td><p>The is playing function of the audio group.</p></td></tr>
<tr id="member-audioplayoneshot"><td><code>AudioPlayOneShot</code></td><td><code>92</code></td><td><p>The play one shot function of the audio group.</p></td></tr>
<tr id="member-audiosetgroupgain"><td><code>AudioSetGroupGain</code></td><td><code>93</code></td><td><p>The set group gain function of the audio group.</p></td></tr>
<tr id="member-audiogetgroupgain"><td><code>AudioGetGroupGain</code></td><td><code>94</code></td><td><p>The get group gain function of the audio group.</p></td></tr>
<tr id="member-audiosetmastergain"><td><code>AudioSetMasterGain</code></td><td><code>95</code></td><td><p>The set master gain function of the audio group.</p></td></tr>
<tr id="member-audiogetmastergain"><td><code>AudioGetMasterGain</code></td><td><code>96</code></td><td><p>The get master gain function of the audio group.</p></td></tr>
<tr id="member-audioclipduration"><td><code>AudioClipDuration</code></td><td><code>97</code></td><td><p>The clip duration function of the audio group.</p></td></tr>
<tr id="member-inputsetcursormode"><td><code>InputSetCursorMode</code></td><td><code>98</code></td><td><p>The set cursor mode function of the input group.</p></td></tr>
<tr id="member-inputgetcursormode"><td><code>InputGetCursorMode</code></td><td><code>99</code></td><td><p>The get cursor mode function of the input group.</p></td></tr>
<tr id="member-inputgamepadname"><td><code>InputGamepadName</code></td><td><code>100</code></td><td><p>The gamepad name function of the input group.</p></td></tr>
<tr id="member-inputinjectkey"><td><code>InputInjectKey</code></td><td><code>101</code></td><td><p>The inject key function of the input group.</p></td></tr>
<tr id="member-inputinjectmousebutton"><td><code>InputInjectMouseButton</code></td><td><code>102</code></td><td><p>The inject mouse button function of the input group.</p></td></tr>
<tr id="member-inputinjectmousemove"><td><code>InputInjectMouseMove</code></td><td><code>103</code></td><td><p>The inject mouse move function of the input group.</p></td></tr>
<tr id="member-inputinjectgamepadbutton"><td><code>InputInjectGamepadButton</code></td><td><code>104</code></td><td><p>The inject gamepad button function of the input group.</p></td></tr>
<tr id="member-inputinjectgamepadaxis"><td><code>InputInjectGamepadAxis</code></td><td><code>105</code></td><td><p>The inject gamepad axis function of the input group.</p></td></tr>
<tr id="member-inputclipboardget"><td><code>InputClipboardGet</code></td><td><code>106</code></td><td><p>The clipboard get function of the input group.</p></td></tr>
<tr id="member-inputclipboardset"><td><code>InputClipboardSet</code></td><td><code>107</code></td><td><p>The clipboard set function of the input group.</p></td></tr>
<tr id="member-assetrefget"><td><code>AssetRefGet</code></td><td><code>108</code></td><td><p>The ref get function of the asset group.</p></td></tr>
<tr id="member-assetrefbind"><td><code>AssetRefBind</code></td><td><code>109</code></td><td><p>The ref bind function of the asset group.</p></td></tr>
<tr id="member-assetfind"><td><code>AssetFind</code></td><td><code>110</code></td><td><p>The find function of the asset group.</p></td></tr>
<tr id="member-assetpathof"><td><code>AssetPathOf</code></td><td><code>111</code></td><td><p>The path of function of the asset group.</p></td></tr>
<tr id="member-assetload"><td><code>AssetLoad</code></td><td><code>112</code></td><td><p>The load function of the asset group.</p></td></tr>
<tr id="member-assetloadblocking"><td><code>AssetLoadBlocking</code></td><td><code>113</code></td><td><p>The load blocking function of the asset group.</p></td></tr>
<tr id="member-assetrelease"><td><code>AssetRelease</code></td><td><code>114</code></td><td><p>The release function of the asset group.</p></td></tr>
<tr id="member-assettypeid"><td><code>AssetTypeId</code></td><td><code>115</code></td><td><p>The type id function of the asset group.</p></td></tr>
<tr id="member-diagnosticscheck"><td><code>DiagnosticsCheck</code></td><td><code>116</code></td><td><p>The check function of the diagnostics group.</p></td></tr>
<tr id="member-diagnosticslasterror"><td><code>DiagnosticsLastError</code></td><td><code>117</code></td><td><p>The last error function of the diagnostics group.</p></td></tr>
<tr id="member-diagnosticsdrawline"><td><code>DiagnosticsDrawLine</code></td><td><code>118</code></td><td><p>The draw line function of the diagnostics group.</p></td></tr>
<tr id="member-diagnosticsdrawbox"><td><code>DiagnosticsDrawBox</code></td><td><code>119</code></td><td><p>The draw box function of the diagnostics group.</p></td></tr>
<tr id="member-diagnosticsdrawsphere"><td><code>DiagnosticsDrawSphere</code></td><td><code>120</code></td><td><p>The draw sphere function of the diagnostics group.</p></td></tr>
<tr id="member-diagnosticsdrawtext"><td><code>DiagnosticsDrawText</code></td><td><code>121</code></td><td><p>The draw text function of the diagnostics group.</p></td></tr>
<tr id="member-diagnosticsframestats"><td><code>DiagnosticsFrameStats</code></td><td><code>122</code></td><td><p>The frame stats function of the diagnostics group.</p></td></tr>
<tr id="member-diagnosticscallcount"><td><code>DiagnosticsCallCount</code></td><td><code>123</code></td><td><p>The call count function of the diagnostics group.</p></td></tr>
<tr id="member-modulescount"><td><code>ModulesCount</code></td><td><code>124</code></td><td><p>The count function of the modules group.</p></td></tr>
<tr id="member-modulesfind"><td><code>ModulesFind</code></td><td><code>125</code></td><td><p>The find function of the modules group.</p></td></tr>
<tr id="member-modulesinfo"><td><code>ModulesInfo</code></td><td><code>126</code></td><td><p>The info function of the modules group.</p></td></tr>
<tr id="member-modulesname"><td><code>ModulesName</code></td><td><code>127</code></td><td><p>The name function of the modules group.</p></td></tr>
<tr id="member-entitygettagtext"><td><code>EntityGetTagText</code></td><td><code>128</code></td><td><p>The get tag text function of the entity group.</p></td></tr>
<tr id="member-entityspawn"><td><code>EntitySpawn</code></td><td><code>129</code></td><td><p>The spawn function of the entity group.</p></td></tr>
<tr id="member-cameramain"><td><code>CameraMain</code></td><td><code>130</code></td><td><p>The main function of the camera group.</p></td></tr>
<tr id="member-camerascreenray"><td><code>CameraScreenRay</code></td><td><code>131</code></td><td><p>The screen ray function of the camera group.</p></td></tr>
<tr id="member-camerascreentoworld"><td><code>CameraScreenToWorld</code></td><td><code>132</code></td><td><p>The screen to world function of the camera group.</p></td></tr>
<tr id="member-cameraworldtoscreen"><td><code>CameraWorldToScreen</code></td><td><code>133</code></td><td><p>The world to screen function of the camera group.</p></td></tr>
<tr id="member-renderresolvesettings"><td><code>RenderResolveSettings</code></td><td><code>134</code></td><td><p>The resolve settings function of the render group.</p></td></tr>
<tr id="member-renderinggetantialiasing"><td><code>RenderingGetAntiAliasing</code></td><td><code>135</code></td><td><p>The get anti aliasing function of the rendering group.</p></td></tr>
<tr id="member-renderingsetantialiasing"><td><code>RenderingSetAntiAliasing</code></td><td><code>136</code></td><td><p>The set anti aliasing function of the rendering group.</p></td></tr>
<tr id="member-renderingsupportedmsaasamplecounts"><td><code>RenderingSupportedMsaaSampleCounts</code></td><td><code>137</code></td><td><p>The supported msaa sample counts function of the rendering group.</p></td></tr>
<tr id="member-timesetscale"><td><code>TimeSetScale</code></td><td><code>138</code></td><td><p>The set scale function of the time group.</p></td></tr>
<tr id="member-uiisalive"><td><code>UiIsAlive</code></td><td><code>139</code></td><td><p>The is alive function of the ui group.</p></td></tr>
<tr id="member-uimatches"><td><code>UiMatches</code></td><td><code>140</code></td><td><p>The matches function of the ui group.</p></td></tr>
<tr id="member-uifindregistered"><td><code>UiFindRegistered</code></td><td><code>141</code></td><td><p>The find registered function of the ui group.</p></td></tr>
<tr id="member-uigetbool"><td><code>UiGetBool</code></td><td><code>142</code></td><td><p>The get bool function of the ui group.</p></td></tr>
<tr id="member-uisetbool"><td><code>UiSetBool</code></td><td><code>143</code></td><td><p>The set bool function of the ui group.</p></td></tr>
<tr id="member-uigeti32"><td><code>UiGetI32</code></td><td><code>144</code></td><td><p>The get i32 function of the ui group.</p></td></tr>
<tr id="member-uiseti32"><td><code>UiSetI32</code></td><td><code>145</code></td><td><p>The set i32 function of the ui group.</p></td></tr>
<tr id="member-uigetf32"><td><code>UiGetF32</code></td><td><code>146</code></td><td><p>The get f32 function of the ui group.</p></td></tr>
<tr id="member-uisetf32"><td><code>UiSetF32</code></td><td><code>147</code></td><td><p>The set f32 function of the ui group.</p></td></tr>
<tr id="member-uigetcolour"><td><code>UiGetColour</code></td><td><code>148</code></td><td><p>The get colour function of the ui group.</p></td></tr>
<tr id="member-uisetcolour"><td><code>UiSetColour</code></td><td><code>149</code></td><td><p>The set colour function of the ui group.</p></td></tr>
<tr id="member-uigetstring"><td><code>UiGetString</code></td><td><code>150</code></td><td><p>The get string function of the ui group.</p></td></tr>
<tr id="member-uisetstring"><td><code>UiSetString</code></td><td><code>151</code></td><td><p>The set string function of the ui group.</p></td></tr>
<tr id="member-uigetasset"><td><code>UiGetAsset</code></td><td><code>152</code></td><td><p>The get asset function of the ui group.</p></td></tr>
<tr id="member-uisetasset"><td><code>UiSetAsset</code></td><td><code>153</code></td><td><p>The set asset function of the ui group.</p></td></tr>
<tr id="member-uisubscribe"><td><code>UiSubscribe</code></td><td><code>154</code></td><td><p>The subscribe function of the ui group.</p></td></tr>
<tr id="member-uiunsubscribe"><td><code>UiUnsubscribe</code></td><td><code>155</code></td><td><p>The unsubscribe function of the ui group.</p></td></tr>
<tr id="member-uishowscreen"><td><code>UiShowScreen</code></td><td><code>156</code></td><td><p>The show screen function of the ui group.</p></td></tr>
<tr id="member-savegetdirectory"><td><code>SaveGetDirectory</code></td><td><code>157</code></td><td><p>The get directory function of the save group.</p></td></tr>
<tr id="member-applicationquit"><td><code>ApplicationQuit</code></td><td><code>158</code></td><td><p>The quit function of the application group.</p></td></tr>
<tr id="member-windowgetstate"><td><code>WindowGetState</code></td><td><code>159</code></td><td><p>The get state function of the window group.</p></td></tr>
<tr id="member-windowgettitle"><td><code>WindowGetTitle</code></td><td><code>160</code></td><td><p>The get title function of the window group.</p></td></tr>
<tr id="member-windowsettitle"><td><code>WindowSetTitle</code></td><td><code>161</code></td><td><p>The set title function of the window group.</p></td></tr>
<tr id="member-windowsetsize"><td><code>WindowSetSize</code></td><td><code>162</code></td><td><p>The set size function of the window group.</p></td></tr>
<tr id="member-windowsetfullscreen"><td><code>WindowSetFullscreen</code></td><td><code>163</code></td><td><p>The set fullscreen function of the window group.</p></td></tr>
<tr id="member-rendermeshexists"><td><code>RenderMeshExists</code></td><td><code>164</code></td><td><p>The mesh exists function of the render group.</p></td></tr>
<tr id="member-rendermeshgetasset"><td><code>RenderMeshGetAsset</code></td><td><code>165</code></td><td><p>The mesh get asset function of the render group.</p></td></tr>
<tr id="member-rendermeshsetasset"><td><code>RenderMeshSetAsset</code></td><td><code>166</code></td><td><p>The mesh set asset function of the render group.</p></td></tr>
<tr id="member-rendermeshgetshadow"><td><code>RenderMeshGetShadow</code></td><td><code>167</code></td><td><p>The mesh get shadow function of the render group.</p></td></tr>
<tr id="member-rendermeshsetshadow"><td><code>RenderMeshSetShadow</code></td><td><code>168</code></td><td><p>The mesh set shadow function of the render group.</p></td></tr>
<tr id="member-rendermeshgetcolour"><td><code>RenderMeshGetColour</code></td><td><code>169</code></td><td><p>The mesh get colour function of the render group.</p></td></tr>
<tr id="member-rendermeshsetcolour"><td><code>RenderMeshSetColour</code></td><td><code>170</code></td><td><p>The mesh set colour function of the render group.</p></td></tr>
<tr id="member-uipresent"><td><code>UiPresent</code></td><td><code>171</code></td><td><p>The present function of the ui group.</p></td></tr>
<tr id="member-assetupdatescriptrefs"><td><code>AssetUpdateScriptRefs</code></td><td><code>172</code></td><td><p>The update script refs function of the asset group.</p></td></tr>
<tr id="member-physicsdropthrough"><td><code>PhysicsDropThrough</code></td><td><code>173</code></td><td><p>The drop through function of the physics group.</p></td></tr>
<tr id="member-physicsignorecollision"><td><code>PhysicsIgnoreCollision</code></td><td><code>174</code></td><td><p>The ignore collision function of the physics group.</p></td></tr>
<tr id="member-physicssleep"><td><code>PhysicsSleep</code></td><td><code>175</code></td><td><p>The sleep function of the physics group.</p></td></tr>
<tr id="member-physicsshapecastall"><td><code>PhysicsShapeCastAll</code></td><td><code>176</code></td><td><p>The shape cast all function of the physics group.</p></td></tr>
<tr id="member-audiofadeto"><td><code>AudioFadeTo</code></td><td><code>177</code></td><td><p>The fade to function of the audio group.</p></td></tr>
<tr id="member-audiosetgrouppaused"><td><code>AudioSetGroupPaused</code></td><td><code>178</code></td><td><p>The set group paused function of the audio group.</p></td></tr>
<tr id="member-scenekeep"><td><code>SceneKeep</code></td><td><code>179</code></td><td><p>The keep function of the scene group.</p></td></tr>
<tr id="member-spriteanimationplay"><td><code>SpriteAnimationPlay</code></td><td><code>180</code></td><td><p>The play function of the <code>sprite_animation</code> group.</p></td></tr>
<tr id="member-spriteanimationstop"><td><code>SpriteAnimationStop</code></td><td><code>181</code></td><td><p>The stop function of the <code>sprite_animation</code> group.</p></td></tr>
<tr id="member-spriteanimationisplaying"><td><code>SpriteAnimationIsPlaying</code></td><td><code>182</code></td><td><p>The is playing function of the <code>sprite_animation</code> group.</p></td></tr>
<tr id="member-renderparticlesemit"><td><code>RenderParticlesEmit</code></td><td><code>183</code></td><td><p>The particles emit function of the render group.</p></td></tr>
<tr id="member-renderlinesetpoints"><td><code>RenderLineSetPoints</code></td><td><code>184</code></td><td><p>The line set points function of the render group.</p></td></tr>
<tr id="member-rendertrailclear"><td><code>RenderTrailClear</code></td><td><code>185</code></td><td><p>The trail clear function of the render group.</p></td></tr>
<tr id="member-scenerequesttracked"><td><code>SceneRequestTracked</code></td><td><code>186</code></td><td><p>The request tracked function of the scene group.</p></td></tr>
<tr id="member-sceneloadresult"><td><code>SceneLoadResult</code></td><td><code>187</code></td><td><p>The load result function of the scene group.</p></td></tr>
<tr id="member-cameradrawnray"><td><code>CameraDrawnRay</code></td><td><code>188</code></td><td><p>The drawn ray function of the camera group.</p></td></tr>
<tr id="member-spriteanimationreadframe"><td><code>SpriteAnimationReadFrame</code></td><td><code>189</code></td><td><p>The read frame function of the <code>sprite_animation</code> group.</p></td></tr>
<tr id="member-physicscharactertryjump"><td><code>PhysicsCharacterTryJump</code></td><td><code>190</code></td><td><p>The character try jump function of the physics group.</p></td></tr>
</tbody>
</table>

<!-- doc-legacy-anchors:start -->
<a id="member-assetstateof"></a>
<a id="member-assettypeof"></a>
<a id="member-transformsetparent"></a>
<!-- doc-legacy-anchors:end -->
