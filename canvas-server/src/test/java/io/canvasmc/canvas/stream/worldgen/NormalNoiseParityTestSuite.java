package io.canvasmc.canvas.stream.worldgen;

import org.junit.platform.suite.api.SelectClasses;
import org.junit.platform.suite.api.Suite;
import org.junit.platform.suite.api.SuiteDisplayName;

@Suite
@SuiteDisplayName("Native NormalNoise parity")
@SelectClasses(NormalNoiseParityTest.class)
public class NormalNoiseParityTestSuite {
}
